# -*- coding: utf-8 -*-
"""
sound_ref_capture.py
====================
Automatise le workflow « vidéo de référence -> projet REAPER » pour un objet Unreal :

  1. Pilote OBS Studio (obs-websocket v5) : démarre l'enregistrement, l'arrête
     à la demande (touche S / Entrée / Ctrl+C) et récupère le chemin du fichier.
  2. Détermine le nom de l'objet travaillé dans Unreal.
  3. Copie la template REAPER (.RPP) vers <PROJECTS_DIR>/<Objet>/<Objet>.RPP
     (sans jamais écraser : suffixe horodaté si le nom existe déjà).
  4. Lance REAPER avec ce projet + le ReaScript « reaper/SoundRef_Import_Reference_Video.lua »
     qui pose la vidéo sur la piste « VIDEO » à 0 s (piste créée si absente),
     puis enregistre le projet.

Dépendances
-----------
    Python 3.9+ (Windows)
    pip install obsws-python          # client obs-websocket v5 (OBS 28 et plus)

Usage
-----
    python sound_ref_capture.py --setup             # fenêtre de configuration (permanente)
    python sound_ref_capture.py                     # nom via OBJECT_NAME / Unreal / saisie
    python sound_ref_capture.py --objet "Door_Metal_Heavy"
    python sound_ref_capture.py --video "D:\\Captures\\clip.mp4" --objet Lamp   # sans OBS
"""

from __future__ import annotations

import argparse
import datetime as dt
import json
import logging
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

# =============================================================================
# CONFIGURATION — valeurs PAR DÉFAUT
# -----------------------------------------------------------------------------
# Les réglages se font dans la fenêtre de setup :
#     python sound_ref_capture.py --setup
# Ils sont enregistrés dans CONFIG_FILE (ci-dessous) et remplacent ces valeurs.
# La fenêtre s'ouvre aussi d'elle-même au premier lancement.
# =============================================================================

# Fichier de configuration permanent (hors du dépôt : survit aux mises à jour).
CONFIG_FILE = Path(os.environ.get("APPDATA", str(Path.home()))) / "SoundRefCapture" / "config.json"

# --- Nom de l'objet ----------------------------------------------------------
# Laisser vide ("") pour le déterminer automatiquement, dans cet ordre :
#   argument --objet  >  cette variable  >  fichier écrit par Unreal  >  saisie clavier
OBJECT_NAME = ""

# Fichier JSON écrit par Unreal (voir le snippet Unreal Python dans le README / en bas).
# Contenu attendu : {"object_name": "Door_Metal_Heavy", "timestamp": "..."}
UNREAL_OBJECT_FILE = Path(os.environ.get("LOCALAPPDATA", "C:/Temp")) / "SoundRefCapture" / "current_object.json"
# Au-delà de cet âge (heures), le fichier Unreal est jugé périmé et on demande confirmation.
UNREAL_OBJECT_MAX_AGE_H = 12

# --- OBS Studio --------------------------------------------------------------
OBS_EXE = Path(r"C:\Program Files\obs-studio\bin\64bit\obs64.exe")
OBS_HOST = "localhost"
OBS_PORT = 4455                    # OBS > Outils > Paramètres du serveur WebSocket
OBS_PASSWORD = "CHANGE_ME"         # idem (laisser "" si l'authentification est désactivée)
OBS_LAUNCH_IF_NEEDED = True        # lancer OBS s'il ne répond pas
OBS_LAUNCH_TIMEOUT_S = 30          # temps max pour que le WebSocket réponde après lancement
# Scène OBS à activer avant l'enregistrement (contenant la capture de fenêtre Unreal
# et la source « Audio du bureau »). "" = garder la scène courante.
OBS_SCENE = "Unreal Capture"
# Dossier d'enregistrement imposé à OBS. None = garder celui réglé dans OBS.
OBS_RECORD_DIR: Path | None = Path(r"D:\Captures\OBS")

# --- REAPER ------------------------------------------------------------------
REAPER_EXE = Path(r"C:\Program Files\REAPER (x64)\reaper.exe")
REAPER_TEMPLATE = Path(r"D:\Audio\Templates\SoundDesign_Object.RPP")   # jamais modifiée
PROJECTS_DIR = Path(r"D:\Audio\Projects\Objects")
# ReaScript Lua qui importe la vidéo (dossier reaper/ du dépôt sound-tools).
REAPER_IMPORT_SCRIPT = Path(__file__).resolve().parent.parent / "reaper" / "SoundRef_Import_Reference_Video.lua"
VIDEO_TRACK_NAME = "VIDEO"
# Copier la vidéo dans <projet>/Video/ (projet autonome et archivable) plutôt que
# de référencer le fichier dans le dossier OBS.
COPY_VIDEO_TO_PROJECT = True
# Lancer REAPER dans une instance déjà ouverte (nouvel onglet de projet) si possible.
REAPER_USE_EXISTING_INSTANCE = True

# =============================================================================
# FIN DE LA CONFIGURATION
# =============================================================================

log = logging.getLogger("SoundRef")

# Réglages modifiables dans la fenêtre de setup et sauvegardés dans CONFIG_FILE.
# Type : "path" (chemin obligatoire), "path_opt" (chemin facultatif, vide = None),
#        "str", "int", "bool".
CONFIG_SPEC: dict[str, str] = {
    "REAPER_TEMPLATE": "path",
    "PROJECTS_DIR": "path",
    "REAPER_EXE": "path",
    "VIDEO_TRACK_NAME": "str",
    "COPY_VIDEO_TO_PROJECT": "bool",
    "REAPER_USE_EXISTING_INSTANCE": "bool",
    "OBS_EXE": "path",
    "OBS_HOST": "str",
    "OBS_PORT": "int",
    "OBS_PASSWORD": "str",
    "OBS_SCENE": "str",
    "OBS_RECORD_DIR": "path_opt",
    "OBS_LAUNCH_IF_NEEDED": "bool",
    "UNREAL_OBJECT_FILE": "path",
}


# -----------------------------------------------------------------------------
# Configuration persistante
# -----------------------------------------------------------------------------
def current_config() -> dict:
    """Renvoie les réglages actuels sous forme sérialisable en JSON."""
    out = {}
    for key, kind in CONFIG_SPEC.items():
        val = globals()[key]
        if kind in ("path", "path_opt"):
            out[key] = "" if val is None else str(val)
        else:
            out[key] = val
    return out


def apply_config(data: dict) -> None:
    """Applique un dictionnaire de réglages aux variables du module (clés inconnues ignorées)."""
    for key, kind in CONFIG_SPEC.items():
        if key not in data:
            continue
        raw = data[key]
        try:
            if kind == "path":
                val = Path(str(raw).strip()) if str(raw).strip() else globals()[key]
            elif kind == "path_opt":
                val = Path(str(raw).strip()) if str(raw or "").strip() else None
            elif kind == "int":
                val = int(raw)
            elif kind == "bool":
                val = raw if isinstance(raw, bool) else str(raw).lower() in ("1", "true", "oui", "yes")
            else:
                val = str(raw)
        except (TypeError, ValueError):
            log.warning("Réglage « %s » invalide dans %s : %r (valeur par défaut gardée)",
                        key, CONFIG_FILE, raw)
            continue
        globals()[key] = val


def load_config() -> bool:
    """Charge CONFIG_FILE s'il existe. Renvoie True si un fichier a été lu."""
    if not CONFIG_FILE.is_file():
        return False
    try:
        data = json.loads(CONFIG_FILE.read_text(encoding="utf-8"))
    except Exception as err:
        raise WorkflowError(f"Configuration illisible ({CONFIG_FILE}) : {err}\n"
                            f"  -> Relance avec --setup pour la réécrire.")
    apply_config(data)
    return True


def save_config(data: dict) -> None:
    """Enregistre les réglages dans CONFIG_FILE et les applique."""
    CONFIG_FILE.parent.mkdir(parents=True, exist_ok=True)
    tmp = CONFIG_FILE.with_suffix(".tmp")
    tmp.write_text(json.dumps(data, indent=2, ensure_ascii=False), encoding="utf-8")
    tmp.replace(CONFIG_FILE)                 # écriture atomique : pas de fichier à moitié écrit
    apply_config(data)
    log.info("Configuration enregistrée : %s", CONFIG_FILE)

# Caractères interdits dans un nom de fichier Windows + noms réservés.
_FORBIDDEN_CHARS = re.compile(r'[<>:"/\\|?*\x00-\x1f]')
_RESERVED_NAMES = {"CON", "PRN", "AUX", "NUL",
                   *(f"COM{i}" for i in range(1, 10)),
                   *(f"LPT{i}" for i in range(1, 10))}


class WorkflowError(Exception):
    """Erreur « attendue » : message clair pour l'utilisateur, pas de traceback."""


# -----------------------------------------------------------------------------
# Utilitaires
# -----------------------------------------------------------------------------
def setup_logging() -> None:
    """Log console lisible : heure, niveau, message."""
    logging.basicConfig(
        level=logging.INFO,
        format="%(asctime)s  %(levelname)-7s %(message)s",
        datefmt="%H:%M:%S",
    )


def step(num: int, title: str) -> None:
    """Affiche un bandeau d'étape."""
    log.info("")
    log.info("=" * 70)
    log.info("ÉTAPE %d — %s", num, title)
    log.info("=" * 70)


def sanitize_object_name(raw: str) -> str:
    """Rend un nom utilisable comme nom de fichier/dossier Windows.

    - remplace les caractères interdits par « _ »,
    - retire espaces et points en fin de nom (refusés par Windows),
    - évite les noms réservés (CON, NUL, COM1…),
    - lève WorkflowError si le résultat est vide.
    """
    name = (raw or "").strip()
    if not name:
        raise WorkflowError("Le nom de l'objet est vide.")

    cleaned = _FORBIDDEN_CHARS.sub("_", name)
    cleaned = re.sub(r"\s+", "_", cleaned)          # pas d'espaces : plus sûr pour les outils
    cleaned = re.sub(r"_+", "_", cleaned).rstrip(" ._")
    if not cleaned:
        raise WorkflowError(f"Le nom d'objet « {raw} » ne contient aucun caractère utilisable.")
    if cleaned.split(".")[0].upper() in _RESERVED_NAMES:
        cleaned = f"_{cleaned}"
    if len(cleaned) > 120:                            # marge pour MAX_PATH
        cleaned = cleaned[:120].rstrip(" ._")

    if cleaned != name:
        log.warning("Nom d'objet nettoyé : « %s » -> « %s »", name, cleaned)
    return cleaned


def wait_for_file_ready(path: Path, timeout_s: float = 30.0) -> None:
    """Attend que le fichier existe et que sa taille soit stable (OBS a fini d'écrire)."""
    deadline = time.monotonic() + timeout_s
    last_size = -1
    stable_count = 0
    while time.monotonic() < deadline:
        if path.is_file():
            size = path.stat().st_size
            if size > 0 and size == last_size:
                stable_count += 1
                if stable_count >= 3:          # ~1,5 s sans changement
                    return
            else:
                stable_count = 0
            last_size = size
        time.sleep(0.5)
    if not path.is_file():
        raise WorkflowError(f"Fichier vidéo introuvable après l'arrêt d'OBS : {path}")
    if path.stat().st_size == 0:
        raise WorkflowError(f"Le fichier vidéo est vide : {path}")
    log.warning("La taille du fichier bouge encore après %.0f s, on continue quand même.", timeout_s)


# -----------------------------------------------------------------------------
# Étape 1 — OBS
# -----------------------------------------------------------------------------
def _import_obsws():
    try:
        import obsws_python as obs  # type: ignore
        return obs
    except ImportError:
        raise WorkflowError("Le module « obsws-python » est absent. Installe-le : pip install obsws-python")


def _obs_is_running() -> bool:
    """Vérifie via tasklist si obs64.exe tourne déjà."""
    try:
        out = subprocess.run(["tasklist", "/FI", "IMAGENAME eq obs64.exe", "/NH"],
                             capture_output=True, text=True, timeout=10).stdout
        return "obs64.exe" in out.lower()
    except Exception:
        return False


def connect_obs():
    """Se connecte au WebSocket d'OBS, en lançant OBS si nécessaire."""
    obs = _import_obsws()

    def try_connect():
        # obsws-python lève une exception si la connexion ou l'auth échoue.
        return obs.ReqClient(host=OBS_HOST, port=OBS_PORT, password=OBS_PASSWORD, timeout=5)

    try:
        client = try_connect()
    except Exception as first_err:
        if _obs_is_running():
            raise WorkflowError(
                f"OBS tourne mais le WebSocket refuse la connexion ({first_err}).\n"
                f"  -> Vérifie OBS > Outils > Paramètres du serveur WebSocket : activé, "
                f"port {OBS_PORT}, mot de passe identique à OBS_PASSWORD."
            )
        if not OBS_LAUNCH_IF_NEEDED:
            raise WorkflowError("OBS n'est pas lancé (et OBS_LAUNCH_IF_NEEDED = False).")
        if not OBS_EXE.is_file():
            raise WorkflowError(f"OBS n'est pas lancé et OBS_EXE est introuvable : {OBS_EXE}")

        log.info("OBS n'est pas lancé : démarrage de %s", OBS_EXE)
        # OBS doit être lancé depuis son dossier bin (sinon erreur « locale introuvable »).
        subprocess.Popen([str(OBS_EXE), "--disable-shutdown-check"], cwd=str(OBS_EXE.parent))

        deadline = time.monotonic() + OBS_LAUNCH_TIMEOUT_S
        client = None
        while time.monotonic() < deadline:
            time.sleep(2)
            try:
                client = try_connect()
                break
            except Exception:
                log.info("  … attente du WebSocket OBS")
        if client is None:
            raise WorkflowError(
                f"Impossible de joindre le WebSocket OBS sur {OBS_HOST}:{OBS_PORT} "
                f"après {OBS_LAUNCH_TIMEOUT_S} s. Le serveur WebSocket est-il activé ?"
            )

    version = client.get_version()
    log.info("Connecté à OBS %s (obs-websocket %s)", version.obs_version, version.obs_web_socket_version)
    return client


def _wait_stop_key() -> None:
    """Bloque jusqu'à S / Entrée / Échap (ou Ctrl+C) en affichant la durée écoulée."""
    import msvcrt  # Windows uniquement
    start = time.monotonic()
    log.info(">>> ENREGISTREMENT EN COURS — appuie sur [S], [Entrée] ou [Échap] pour arrêter <<<")
    try:
        while True:
            if msvcrt.kbhit():
                key = msvcrt.getwch()
                if key.lower() == "s" or key in ("\r", "\n", "\x1b"):
                    break
            elapsed = int(time.monotonic() - start)
            print(f"\r    ● REC  {elapsed // 60:02d}:{elapsed % 60:02d}", end="", flush=True)
            time.sleep(0.2)
    except KeyboardInterrupt:
        pass
    finally:
        print()


def record_with_obs() -> Path:
    """Démarre l'enregistrement OBS, attend l'ordre d'arrêt, renvoie le chemin du fichier."""
    client = connect_obs()
    try:
        status = client.get_record_status()
        if status.output_active:
            raise WorkflowError("OBS enregistre déjà. Arrête l'enregistrement en cours puis relance.")

        if OBS_SCENE:
            scenes = [s["sceneName"] for s in client.get_scene_list().scenes]
            if OBS_SCENE not in scenes:
                raise WorkflowError(f"Scène OBS « {OBS_SCENE} » introuvable. Scènes disponibles : {scenes}")
            client.set_current_program_scene(OBS_SCENE)
            log.info("Scène OBS active : %s", OBS_SCENE)

        if OBS_RECORD_DIR is not None:
            OBS_RECORD_DIR.mkdir(parents=True, exist_ok=True)
            try:
                # SetRecordDirectory : obs-websocket 5.3+ (OBS 30+) et obsws-python récent.
                client.set_record_directory(str(OBS_RECORD_DIR))
                log.info("Dossier d'enregistrement OBS : %s", OBS_RECORD_DIR)
            except Exception as err:
                log.warning("Impossible d'imposer le dossier d'enregistrement (%s) : "
                            "on garde celui réglé dans OBS.", err)

        client.start_record()
        log.info("Enregistrement OBS démarré.")
        _wait_stop_key()

        log.info("Arrêt de l'enregistrement…")
        resp = client.stop_record()
        video = Path(resp.output_path)      # StopRecord renvoie le chemin exact du fichier
        log.info("Fichier produit par OBS : %s", video)
    finally:
        try:
            client.disconnect()
        except Exception:
            pass

    wait_for_file_ready(video)
    if video.suffix.lower() == ".mkv":
        log.warning("Vidéo en .mkv : REAPER la lit moins bien que le .mp4/.mov. "
                    "Conseil : OBS > Sortie > Format = MP4 fragmenté (ou activer le remux auto).")
    return video


# -----------------------------------------------------------------------------
# Étape 2 — Nom de l'objet
# -----------------------------------------------------------------------------
def _read_unreal_object_file() -> str | None:
    """Lit le nom écrit par Unreal. Renvoie None si absent/illisible."""
    if not UNREAL_OBJECT_FILE.is_file():
        return None
    try:
        data = json.loads(UNREAL_OBJECT_FILE.read_text(encoding="utf-8"))
        name = str(data.get("object_name", "")).strip()
    except Exception as err:
        log.warning("Fichier Unreal illisible (%s) : %s", UNREAL_OBJECT_FILE, err)
        return None
    if not name:
        return None

    age_h = (time.time() - UNREAL_OBJECT_FILE.stat().st_mtime) / 3600
    if age_h > UNREAL_OBJECT_MAX_AGE_H:
        answer = input(f"Le nom fourni par Unreal (« {name} ») date de {age_h:.0f} h. "
                       f"L'utiliser ? [o/N] ").strip().lower()
        if answer not in ("o", "oui", "y", "yes"):
            return None
    return name


def resolve_object_name(cli_name: str | None) -> str:
    """Choisit le nom selon la priorité : CLI > OBJECT_NAME > Unreal > saisie."""
    if cli_name:
        source, raw = "argument --objet", cli_name
    elif OBJECT_NAME.strip():
        source, raw = "variable OBJECT_NAME", OBJECT_NAME
    else:
        raw = _read_unreal_object_file()
        source = f"fichier Unreal ({UNREAL_OBJECT_FILE})"
        if not raw:
            source = "saisie clavier"
            raw = input("Nom de l'objet travaillé dans Unreal : ")
    log.info("Nom de l'objet (%s) : %s", source, raw)
    return sanitize_object_name(raw)


# -----------------------------------------------------------------------------
# Étape 3 — Projet REAPER (copie de la template)
# -----------------------------------------------------------------------------
def find_reaper() -> Path:
    """Trouve reaper.exe : constante, puis emplacements usuels, puis PATH."""
    candidates = [
        REAPER_EXE,
        Path(r"C:\Program Files\REAPER (x64)\reaper.exe"),
        Path(r"C:\Program Files\REAPER\reaper.exe"),
    ]
    on_path = shutil.which("reaper")
    if on_path:
        candidates.append(Path(on_path))
    for c in candidates:
        if c.is_file():
            return c
    raise WorkflowError(f"REAPER introuvable. Corrige REAPER_EXE (actuel : {REAPER_EXE}).")


def create_project(object_name: str) -> Path:
    """Copie la template vers un dossier projet unique et renvoie le chemin du .RPP."""
    if not REAPER_TEMPLATE.is_file():
        raise WorkflowError(f"Template REAPER introuvable : {REAPER_TEMPLATE}")
    PROJECTS_DIR.mkdir(parents=True, exist_ok=True)

    # Nom unique : Objet, sinon Objet_AAAAMMJJ_HHMMSS (et _2, _3… en dernier recours).
    base = object_name
    project_name = base
    if (PROJECTS_DIR / project_name).exists():
        project_name = f"{base}_{dt.datetime.now():%Y%m%d_%H%M%S}"
        n = 2
        while (PROJECTS_DIR / project_name).exists():
            project_name = f"{base}_{dt.datetime.now():%Y%m%d_%H%M%S}_{n}"
            n += 1
        log.warning("Un projet « %s » existe déjà : nouveau nom « %s »", base, project_name)

    project_dir = PROJECTS_DIR / project_name
    project_dir.mkdir(parents=True)          # échoue si existe : pas d'écrasement possible
    rpp = project_dir / f"{project_name}.RPP"
    shutil.copy2(REAPER_TEMPLATE, rpp)       # la template d'origine n'est jamais touchée
    log.info("Projet créé à partir de la template : %s", rpp)
    return rpp


def prepare_video(video: Path, rpp: Path) -> Path:
    """Copie (optionnelle) de la vidéo dans le dossier du projet."""
    if not video.is_file():
        raise WorkflowError(f"Fichier vidéo absent : {video}")
    if not COPY_VIDEO_TO_PROJECT:
        return video
    dest_dir = rpp.parent / "Video"
    dest_dir.mkdir(exist_ok=True)
    dest = dest_dir / f"{rpp.stem}_REF{video.suffix.lower()}"
    shutil.copy2(video, dest)
    log.info("Vidéo copiée dans le projet : %s", dest)
    return dest


# -----------------------------------------------------------------------------
# Étape 4 — Lancement de REAPER + import de la vidéo sur la piste VIDEO
# -----------------------------------------------------------------------------
def write_import_request(rpp: Path, video: Path) -> Path:
    """Écrit le fichier de consigne lu par le ReaScript (à côté du .RPP)."""
    req = rpp.with_suffix(".import.txt")
    req.write_text(
        f"VIDEO={video}\n"
        f"TRACK={VIDEO_TRACK_NAME}\n"
        f"POSITION=0\n",
        encoding="utf-8",
    )
    log.info("Consigne d'import écrite : %s", req)
    return req


def launch_reaper(rpp: Path) -> None:
    """Lance REAPER : ouvre le projet puis exécute le ReaScript d'import.

    REAPER traite ses arguments dans l'ordre : le .RPP est chargé, puis le .lua
    est exécuté dans ce projet. Le script enregistre le projet à la fin.
    """
    reaper = find_reaper()
    if not REAPER_IMPORT_SCRIPT.is_file():
        raise WorkflowError(f"ReaScript d'import introuvable : {REAPER_IMPORT_SCRIPT}")

    cmd = [str(reaper)]
    if REAPER_USE_EXISTING_INSTANCE:
        cmd.append("-nonewinst")             # réutilise une instance ouverte s'il y en a une
    cmd += [str(rpp), str(REAPER_IMPORT_SCRIPT)]
    log.info("Lancement de REAPER : %s", " ".join(f'"{c}"' for c in cmd))
    subprocess.Popen(cmd, cwd=str(reaper.parent))
    log.info("REAPER lancé. Le script Lua va poser la vidéo sur « %s » à 0 s et enregistrer.",
             VIDEO_TRACK_NAME)


# -----------------------------------------------------------------------------
# Programme principal
# -----------------------------------------------------------------------------
def main() -> int:
    setup_logging()
    parser = argparse.ArgumentParser(description="Capture OBS -> projet REAPER pour un objet Unreal.")
    parser.add_argument("--objet", help="Nom de l'objet (prioritaire sur tout le reste).")
    parser.add_argument("--video", help="Vidéo existante : saute la capture OBS.")
    parser.add_argument("--setup", action="store_true",
                        help="Ouvre la fenêtre de configuration (template, dossiers, OBS…) puis quitte.")
    args = parser.parse_args()

    try:
        # --- Configuration : fenêtre de setup sur demande ou au premier lancement ---
        has_config = load_config()
        if args.setup or not has_config:
            if not has_config:
                log.info("Aucune configuration trouvée (%s) : ouverture de la fenêtre de setup.", CONFIG_FILE)
            import setup_gui  # même dossier que ce script
            saved = setup_gui.run(sys.modules[__name__])
            if args.setup:
                return 0 if saved else 1
            if not saved:
                raise WorkflowError("Configuration annulée : rien n'a été lancé.")
        log.info("Configuration : %s", CONFIG_FILE)

        # Le nom est demandé AVANT la capture : une faute de frappe ne fait pas perdre la prise.
        step(1, "Identification de l'objet")
        object_name = resolve_object_name(args.objet)

        step(2, "Capture vidéo + audio avec OBS")
        if args.video:
            video = Path(args.video)
            if not video.is_file():
                raise WorkflowError(f"Fichier vidéo absent : {video}")
            log.info("Capture OBS sautée, vidéo fournie : %s", video)
        else:
            video = record_with_obs()

        step(3, "Création du projet REAPER depuis la template")
        rpp = create_project(object_name)
        video_in_project = prepare_video(video, rpp)

        step(4, f"Ouverture de REAPER et import sur la piste « {VIDEO_TRACK_NAME} »")
        write_import_request(rpp, video_in_project)
        launch_reaper(rpp)

        log.info("")
        log.info("Terminé ✔  Projet : %s", rpp)
        return 0

    except WorkflowError as err:
        log.error("%s", err)
    except KeyboardInterrupt:
        log.error("Interrompu par l'utilisateur.")
    except Exception:
        log.exception("Erreur inattendue :")
    return 1


if __name__ == "__main__":
    sys.exit(main())


# =============================================================================
# SNIPPET UNREAL (optionnel) — à exécuter dans l'éditeur (Output Log > Python,
# ou bouton Editor Utility) pour publier le nom de l'objet courant :
#
#   import unreal, json, os, datetime
#   actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem).get_selected_level_actors()
#   assets = unreal.EditorUtilityLibrary.get_selected_assets()
#   name = actors[0].get_actor_label() if actors else (assets[0].get_name() if assets else "")
#   path = os.path.join(os.environ["LOCALAPPDATA"], "SoundRefCapture", "current_object.json")
#   os.makedirs(os.path.dirname(path), exist_ok=True)
#   with open(path, "w", encoding="utf-8") as f:
#       json.dump({"object_name": name, "timestamp": datetime.datetime.now().isoformat()}, f)
#   unreal.log(f"[SoundRefCapture] objet courant : {name}")
# =============================================================================
