# -*- coding: utf-8 -*-
"""
setup_gui.py — fenêtre de configuration de sound_ref_capture.py
================================================================
Permet de choisir une fois pour toutes la template REAPER, le dossier des
projets, les exécutables, les réglages OBS, etc. Les valeurs sont enregistrées
dans %APPDATA%\\SoundRefCapture\\config.json (voir CONFIG_FILE).

Lancement :
    python sound_ref_capture.py --setup        (recommandé)
    python setup_gui.py                        (équivalent)

Aucune dépendance : tkinter est livré avec Python sous Windows.
« Lire les scènes OBS » utilise obsws-python s'il est installé.
"""

from __future__ import annotations

import tkinter as tk
from pathlib import Path
from tkinter import filedialog, messagebox, ttk


class SetupWindow:
    """Fenêtre de réglages. `app` est le module sound_ref_capture déjà chargé."""

    def __init__(self, app):
        self.app = app
        self.saved = False
        self.vars: dict[str, tk.Variable] = {}

        self.root = tk.Tk()
        self.root.title("SoundRef — Configuration")
        self.root.resizable(True, False)
        self.root.minsize(720, 0)
        self.root.columnconfigure(0, weight=1)

        cfg = app.current_config()

        # --- REAPER -----------------------------------------------------------
        reaper = self._section("REAPER", 0)
        self._path_row(reaper, 0, "Template (.RPP)", "REAPER_TEMPLATE", cfg, kind="file",
                       filetypes=[("Projet REAPER", "*.rpp *.RPP"), ("Tous les fichiers", "*.*")])
        self._path_row(reaper, 1, "Dossier des projets", "PROJECTS_DIR", cfg, kind="dir")
        self._path_row(reaper, 2, "reaper.exe", "REAPER_EXE", cfg, kind="file",
                       filetypes=[("Programme", "*.exe")])
        self._text_row(reaper, 3, "Nom de la piste vidéo", "VIDEO_TRACK_NAME", cfg)
        self._check_row(reaper, 4, "Copier la vidéo dans le dossier du projet (sous-dossier Video)",
                        "COPY_VIDEO_TO_PROJECT", cfg)
        self._check_row(reaper, 5, "Ouvrir dans le REAPER déjà lancé (s'il y en a un)",
                        "REAPER_USE_EXISTING_INSTANCE", cfg)

        # --- OBS --------------------------------------------------------------
        obs = self._section("OBS Studio", 1)
        self._path_row(obs, 0, "obs64.exe", "OBS_EXE", cfg, kind="file",
                       filetypes=[("Programme", "*.exe")])
        self._text_row(obs, 1, "Hôte WebSocket", "OBS_HOST", cfg)
        self._text_row(obs, 2, "Port WebSocket", "OBS_PORT", cfg, width=8)
        self._password_row(obs, 3, cfg)
        self._scene_row(obs, 4, cfg)
        self._path_row(obs, 5, "Dossier d'enregistrement\n(vide = celui d'OBS)", "OBS_RECORD_DIR",
                       cfg, kind="dir")
        self._check_row(obs, 6, "Lancer OBS automatiquement s'il n'est pas ouvert",
                        "OBS_LAUNCH_IF_NEEDED", cfg)

        # --- Unreal -----------------------------------------------------------
        ue = self._section("Unreal", 2)
        self._path_row(ue, 0, "Fichier « objet courant »\n(écrit par le snippet Unreal)",
                       "UNREAL_OBJECT_FILE", cfg, kind="save",
                       filetypes=[("JSON", "*.json")])

        # --- Bas de fenêtre ---------------------------------------------------
        bottom = ttk.Frame(self.root, padding=(10, 4, 10, 10))
        bottom.grid(row=3, column=0, sticky="ew")
        bottom.columnconfigure(0, weight=1)
        ttk.Label(bottom, text=f"Enregistré dans : {app.CONFIG_FILE}", foreground="gray") \
            .grid(row=0, column=0, sticky="w")
        ttk.Button(bottom, text="Annuler", command=self.root.destroy).grid(row=0, column=1, padx=4)
        ttk.Button(bottom, text="Enregistrer", command=self._on_save).grid(row=0, column=2)

        self.root.bind("<Escape>", lambda _e: self.root.destroy())

    # ------------------------------------------------------------------ widgets
    def _section(self, title: str, row: int) -> ttk.LabelFrame:
        frame = ttk.LabelFrame(self.root, text=title, padding=8)
        frame.grid(row=row, column=0, sticky="ew", padx=10, pady=(10 if row == 0 else 4, 4))
        frame.columnconfigure(1, weight=1)
        return frame

    def _path_row(self, parent, row, label, key, cfg, kind, filetypes=None):
        """Ligne : libellé + champ + bouton Parcourir (fichier, dossier ou fichier à créer)."""
        var = tk.StringVar(value=cfg[key])
        self.vars[key] = var
        ttk.Label(parent, text=label).grid(row=row, column=0, sticky="w", padx=(0, 8), pady=2)
        ttk.Entry(parent, textvariable=var).grid(row=row, column=1, sticky="ew", pady=2)

        def browse():
            current = Path(var.get()) if var.get() else None
            start = str(current.parent if current and kind != "dir" else current or "")
            if kind == "dir":
                chosen = filedialog.askdirectory(parent=self.root, initialdir=start or None,
                                                 title=label.replace("\n", " "))
            elif kind == "save":
                chosen = filedialog.asksaveasfilename(parent=self.root, initialdir=start or None,
                                                      initialfile=current.name if current else "",
                                                      filetypes=filetypes, title=label.replace("\n", " "))
            else:
                chosen = filedialog.askopenfilename(parent=self.root, initialdir=start or None,
                                                    filetypes=filetypes, title=label.replace("\n", " "))
            if chosen:
                var.set(str(Path(chosen)))     # chemin au format Windows

        ttk.Button(parent, text="Parcourir…", command=browse).grid(row=row, column=2, padx=(6, 0))

    def _text_row(self, parent, row, label, key, cfg, width=None):
        var = tk.StringVar(value=str(cfg[key]))
        self.vars[key] = var
        ttk.Label(parent, text=label).grid(row=row, column=0, sticky="w", padx=(0, 8), pady=2)
        entry = ttk.Entry(parent, textvariable=var, width=width or 30)
        entry.grid(row=row, column=1, sticky="w" if width else "ew", pady=2)

    def _check_row(self, parent, row, label, key, cfg):
        var = tk.BooleanVar(value=bool(cfg[key]))
        self.vars[key] = var
        ttk.Checkbutton(parent, text=label, variable=var).grid(row=row, column=0, columnspan=3,
                                                              sticky="w", pady=2)

    def _password_row(self, parent, row, cfg):
        var = tk.StringVar(value=cfg["OBS_PASSWORD"])
        self.vars["OBS_PASSWORD"] = var
        ttk.Label(parent, text="Mot de passe WebSocket").grid(row=row, column=0, sticky="w",
                                                              padx=(0, 8), pady=2)
        entry = ttk.Entry(parent, textvariable=var, show="•", width=30)
        entry.grid(row=row, column=1, sticky="w", pady=2)
        show = tk.BooleanVar(value=False)
        ttk.Checkbutton(parent, text="Afficher", variable=show,
                        command=lambda: entry.configure(show="" if show.get() else "•")) \
            .grid(row=row, column=2, sticky="w", padx=(6, 0))

    def _scene_row(self, parent, row, cfg):
        var = tk.StringVar(value=cfg["OBS_SCENE"])
        self.vars["OBS_SCENE"] = var
        ttk.Label(parent, text="Scène à activer\n(vide = scène courante)").grid(
            row=row, column=0, sticky="w", padx=(0, 8), pady=2)
        self.scene_box = ttk.Combobox(parent, textvariable=var, width=40)
        self.scene_box.grid(row=row, column=1, sticky="w", pady=2)
        ttk.Button(parent, text="Lire les scènes OBS", command=self._load_scenes) \
            .grid(row=row, column=2, padx=(6, 0))

    # ---------------------------------------------------------------- actions
    def _load_scenes(self):
        """Se connecte à OBS avec les valeurs saisies (même non enregistrées) et liste les scènes.
        Sert aussi de test de connexion."""
        try:
            import obsws_python as obs
        except ImportError:
            messagebox.showerror("OBS", "Module absent : pip install obsws-python", parent=self.root)
            return
        try:
            port = int(self.vars["OBS_PORT"].get())
            client = obs.ReqClient(host=self.vars["OBS_HOST"].get().strip(), port=port,
                                   password=self.vars["OBS_PASSWORD"].get(), timeout=5)
        except Exception as err:
            messagebox.showerror(
                "OBS", f"Connexion impossible : {err}\n\nOBS est-il ouvert, avec le serveur "
                       f"WebSocket activé (Outils > Paramètres du serveur WebSocket) ?",
                parent=self.root)
            return
        try:
            version = client.get_version().obs_version
            scenes = [s["sceneName"] for s in client.get_scene_list().scenes]
        finally:
            try:
                client.disconnect()
            except Exception:
                pass
        scenes.reverse()                       # OBS renvoie les scènes de bas en haut
        self.scene_box["values"] = scenes
        if scenes and self.vars["OBS_SCENE"].get() not in scenes:
            self.scene_box.set(scenes[0])
        messagebox.showinfo("OBS", f"Connecté à OBS {version}.\n{len(scenes)} scène(s) trouvée(s).",
                            parent=self.root)

    def _collect(self) -> dict:
        return {key: var.get() for key, var in self.vars.items()}

    def _validate(self, data: dict) -> bool:
        """Contrôle les réglages. Erreurs = bloquant ; avertissements = confirmation."""
        errors, warnings = [], []

        tpl = Path(data["REAPER_TEMPLATE"].strip()) if data["REAPER_TEMPLATE"].strip() else None
        if not tpl or not tpl.is_file():
            errors.append("Template REAPER : fichier introuvable.")
        elif tpl.suffix.lower() != ".rpp":
            errors.append("Template REAPER : ce n'est pas un fichier .RPP.")

        proj = data["PROJECTS_DIR"].strip()
        if not proj:
            errors.append("Dossier des projets : à renseigner.")
        elif tpl and Path(proj).resolve() == tpl.parent.resolve():
            warnings.append("Le dossier des projets est celui de la template.")

        if not Path(data["REAPER_EXE"].strip() or "_").is_file():
            errors.append("reaper.exe : fichier introuvable.")

        if not data["VIDEO_TRACK_NAME"].strip():
            errors.append("Nom de la piste vidéo : à renseigner.")

        try:
            if not 1 <= int(data["OBS_PORT"]) <= 65535:
                raise ValueError
        except ValueError:
            errors.append("Port WebSocket : nombre entre 1 et 65535.")

        if data["OBS_LAUNCH_IF_NEEDED"] and not Path(data["OBS_EXE"].strip() or "_").is_file():
            warnings.append("obs64.exe introuvable : OBS ne pourra pas être lancé automatiquement.")
        if data["OBS_PASSWORD"] in ("", "CHANGE_ME"):
            warnings.append("Mot de passe WebSocket vide ou non modifié.")

        if errors:
            messagebox.showerror("Configuration", "\n".join(f"• {e}" for e in errors), parent=self.root)
            return False

        # Création du dossier des projets s'il n'existe pas.
        proj_path = Path(proj)
        if not proj_path.is_dir():
            if not messagebox.askyesno("Configuration",
                                       f"Le dossier des projets n'existe pas :\n{proj_path}\n\nLe créer ?",
                                       parent=self.root):
                return False
            try:
                proj_path.mkdir(parents=True, exist_ok=True)
            except OSError as err:
                messagebox.showerror("Configuration", f"Impossible de créer le dossier : {err}",
                                     parent=self.root)
                return False

        if warnings:
            return messagebox.askyesno("Configuration",
                                       "\n".join(f"• {w}" for w in warnings) + "\n\nEnregistrer quand même ?",
                                       parent=self.root)
        return True

    def _on_save(self):
        data = self._collect()
        if not self._validate(data):
            return
        data["OBS_PORT"] = int(data["OBS_PORT"])
        for key in ("REAPER_TEMPLATE", "PROJECTS_DIR", "REAPER_EXE", "OBS_EXE",
                    "OBS_RECORD_DIR", "UNREAL_OBJECT_FILE", "VIDEO_TRACK_NAME", "OBS_HOST"):
            data[key] = data[key].strip()
        try:
            self.app.save_config(data)
        except OSError as err:
            messagebox.showerror("Configuration", f"Écriture impossible : {err}", parent=self.root)
            return
        self.saved = True
        self.root.destroy()

    def show(self) -> bool:
        self.root.mainloop()
        return self.saved


def run(app) -> bool:
    """Ouvre la fenêtre. Renvoie True si la configuration a été enregistrée."""
    return SetupWindow(app).show()


if __name__ == "__main__":
    import sys
    import sound_ref_capture as app

    app.setup_logging()
    app.load_config()
    sys.exit(0 if run(app) else 1)
