# -*- coding: utf-8 -*-
"""
sound_ref_capture.py
====================
Automates the "reference video -> REAPER project" workflow for an Unreal object:

  1. Gets the name of the object you are working on in Unreal.
  2. Drives OBS Studio (obs-websocket v5): starts recording, stops on demand
     (S / Enter / Esc / Ctrl+C) and gets the exact path of the recorded file.
  3. Creates <PROJECTS_DIR>/<Object>/ (never overwrites: timestamp suffix if the
     name exists) and, if a template is set, copies it to <Object>.RPP.
     With no template, REAPER starts a new project (REAPER's own default
     project template applies) and it is saved as <Object>.RPP.
  4. Starts REAPER with reaper/SoundRef_Import_Reference_Video.lua, which puts
     the video on the "VIDEO" track at 0 s (creates the track if missing) and
     saves the project.

Requirements
------------
    Python 3.9+ (Windows)
    pip install obsws-python          # obs-websocket v5 client (OBS 28 and later)

Usage
-----
    python sound_ref_capture.py --setup             # settings window (saved permanently)
    python sound_ref_capture.py                     # name from OBJECT_NAME / Unreal / prompt
    python sound_ref_capture.py --object "Door_Metal_Heavy"
    python sound_ref_capture.py --video "D:\\Captures\\clip.mp4" --object Lamp   # skip OBS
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
# CONFIGURATION — DEFAULT values
# -----------------------------------------------------------------------------
# Use the settings window to change them:
#     python sound_ref_capture.py --setup
# Settings are saved in CONFIG_FILE (below) and override these values.
# The window also opens by itself on the first run.
# =============================================================================

# Permanent settings file (outside the repository, so updates keep it).
APP_DATA_DIR = Path(os.environ.get("APPDATA", str(Path.home()))) / "SoundRefCapture"
CONFIG_FILE = APP_DATA_DIR / "config.json"
# Import request read by the Lua script. Fixed location: the Lua script finds it
# through %APPDATA%, even when the project has no file name yet (new project).
IMPORT_REQUEST_FILE = APP_DATA_DIR / "pending_import.txt"

# --- Object name -------------------------------------------------------------
# Leave empty ("") to resolve it automatically, in this order:
#   --object argument  >  this variable  >  file written by Unreal  >  prompt
OBJECT_NAME = ""

# JSON file written by Unreal (see the Unreal Python snippet at the end of this file).
# Expected content: {"object_name": "Door_Metal_Heavy", "timestamp": "..."}
UNREAL_OBJECT_FILE = Path(os.environ.get("LOCALAPPDATA", "C:/Temp")) / "SoundRefCapture" / "current_object.json"
# Older than this (hours), the Unreal file is considered stale and you are asked to confirm.
UNREAL_OBJECT_MAX_AGE_H = 12

# --- OBS Studio --------------------------------------------------------------
OBS_EXE = Path(r"C:\Program Files\obs-studio\bin\64bit\obs64.exe")
OBS_HOST = "localhost"
OBS_PORT = 4455                    # OBS > Tools > WebSocket Server Settings
OBS_PASSWORD = "CHANGE_ME"         # same place ("" if authentication is disabled)
OBS_LAUNCH_IF_NEEDED = True        # start OBS if it does not answer
OBS_LAUNCH_TIMEOUT_S = 30          # max wait for the WebSocket after starting OBS
# OBS scene to activate before recording (Unreal window capture + Desktop Audio).
# "" = keep the current scene.
OBS_SCENE = "Unreal Capture"
# Recording folder forced on OBS. None = keep the one set in OBS.
OBS_RECORD_DIR: Path | None = None

# --- REAPER ------------------------------------------------------------------
REAPER_EXE = Path(r"C:\Program Files\REAPER (x64)\reaper.exe")
# Project template (.RPP), never modified. None = new project with REAPER's defaults.
REAPER_TEMPLATE: Path | None = None
PROJECTS_DIR = Path.home() / "Documents" / "REAPER Media" / "Objects"
# Lua ReaScript that imports the video (reaper/ folder of the sound-tools repository).
REAPER_IMPORT_SCRIPT = Path(__file__).resolve().parent.parent / "reaper" / "SoundRef_Import_Reference_Video.lua"
# Track that receives the video. Empty = "VIDEO". Created if missing.
VIDEO_TRACK_NAME = "VIDEO"
DEFAULT_VIDEO_TRACK_NAME = "VIDEO"
# Copy the video into <project>/Video/ (self-contained, archivable project) instead
# of referencing the file in the OBS folder.
COPY_VIDEO_TO_PROJECT = True
# Open in the REAPER instance that is already running, if any.
REAPER_USE_EXISTING_INSTANCE = True

# =============================================================================
# END OF CONFIGURATION
# =============================================================================

log = logging.getLogger("SoundRef")

# Settings edited in the settings window and saved in CONFIG_FILE.
# Kind: "path" (required path), "path_opt" (optional path, empty = None),
#       "str", "int", "bool".
CONFIG_SPEC: dict[str, str] = {
    "REAPER_TEMPLATE": "path_opt",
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

# Characters not allowed in Windows file names, and reserved names.
_FORBIDDEN_CHARS = re.compile(r'[<>:"/\\|?*\x00-\x1f]')
_RESERVED_NAMES = {"CON", "PRN", "AUX", "NUL",
                   *(f"COM{i}" for i in range(1, 10)),
                   *(f"LPT{i}" for i in range(1, 10))}


class WorkflowError(Exception):
    """Expected error: clear message for the user, no traceback."""


# -----------------------------------------------------------------------------
# Persistent settings
# -----------------------------------------------------------------------------
def current_config() -> dict:
    """Returns the current settings in a JSON-serialisable form."""
    out = {}
    for key, kind in CONFIG_SPEC.items():
        val = globals()[key]
        if kind in ("path", "path_opt"):
            out[key] = "" if val is None else str(val)
        else:
            out[key] = val
    return out


def apply_config(data: dict) -> None:
    """Applies a settings dict to the module variables (unknown keys are ignored)."""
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
                val = raw if isinstance(raw, bool) else str(raw).lower() in ("1", "true", "yes")
            else:
                val = str(raw)
        except (TypeError, ValueError):
            log.warning("Invalid setting '%s' in %s: %r (default kept)", key, CONFIG_FILE, raw)
            continue
        globals()[key] = val


def load_config() -> bool:
    """Loads CONFIG_FILE if it exists. Returns True if a file was read."""
    if not CONFIG_FILE.is_file():
        return False
    try:
        data = json.loads(CONFIG_FILE.read_text(encoding="utf-8"))
    except Exception as err:
        raise WorkflowError(f"Unreadable settings file ({CONFIG_FILE}): {err}\n"
                            f"  -> Run again with --setup to rewrite it.")
    apply_config(data)
    return True


def save_config(data: dict) -> None:
    """Saves the settings to CONFIG_FILE and applies them."""
    CONFIG_FILE.parent.mkdir(parents=True, exist_ok=True)
    tmp = CONFIG_FILE.with_suffix(".tmp")
    tmp.write_text(json.dumps(data, indent=2, ensure_ascii=False), encoding="utf-8")
    tmp.replace(CONFIG_FILE)                 # atomic write: never a half-written file
    apply_config(data)
    log.info("Settings saved: %s", CONFIG_FILE)


# -----------------------------------------------------------------------------
# Helpers
# -----------------------------------------------------------------------------
def setup_logging() -> None:
    """Readable console log: time, level, message."""
    logging.basicConfig(
        level=logging.INFO,
        format="%(asctime)s  %(levelname)-7s %(message)s",
        datefmt="%H:%M:%S",
    )


def step(num: int, title: str) -> None:
    """Prints a step banner."""
    log.info("")
    log.info("=" * 70)
    log.info("STEP %d — %s", num, title)
    log.info("=" * 70)


def video_track_name() -> str:
    """Name of the video track; empty setting = DEFAULT_VIDEO_TRACK_NAME."""
    return (VIDEO_TRACK_NAME or "").strip() or DEFAULT_VIDEO_TRACK_NAME


def sanitize_object_name(raw: str) -> str:
    """Makes a name usable as a Windows file/folder name.

    - replaces forbidden characters with "_",
    - strips trailing spaces and dots (refused by Windows),
    - avoids reserved names (CON, NUL, COM1…),
    - raises WorkflowError if nothing usable is left.
    """
    name = (raw or "").strip()
    if not name:
        raise WorkflowError("The object name is empty.")

    cleaned = _FORBIDDEN_CHARS.sub("_", name)
    cleaned = re.sub(r"\s+", "_", cleaned)          # no spaces: safer for other tools
    cleaned = re.sub(r"_+", "_", cleaned).rstrip(" ._")
    if not cleaned:
        raise WorkflowError(f"The object name '{raw}' has no usable characters.")
    if cleaned.split(".")[0].upper() in _RESERVED_NAMES:
        cleaned = f"_{cleaned}"
    if len(cleaned) > 120:                            # margin for MAX_PATH
        cleaned = cleaned[:120].rstrip(" ._")

    if cleaned != name:
        log.warning("Object name cleaned: '%s' -> '%s'", name, cleaned)
    return cleaned


def wait_for_file_ready(path: Path, timeout_s: float = 30.0) -> None:
    """Waits until the file exists and its size is stable (OBS has finished writing)."""
    deadline = time.monotonic() + timeout_s
    last_size = -1
    stable_count = 0
    while time.monotonic() < deadline:
        if path.is_file():
            size = path.stat().st_size
            if size > 0 and size == last_size:
                stable_count += 1
                if stable_count >= 3:          # ~1.5 s without change
                    return
            else:
                stable_count = 0
            last_size = size
        time.sleep(0.5)
    if not path.is_file():
        raise WorkflowError(f"Video file not found after stopping OBS: {path}")
    if path.stat().st_size == 0:
        raise WorkflowError(f"The video file is empty: {path}")
    log.warning("File size still changing after %.0f s, carrying on anyway.", timeout_s)


# -----------------------------------------------------------------------------
# OBS
# -----------------------------------------------------------------------------
def _import_obsws():
    try:
        import obsws_python as obs  # type: ignore
        return obs
    except ImportError:
        raise WorkflowError("The 'obsws-python' module is missing. Install it: pip install obsws-python")


def _obs_is_running() -> bool:
    """Checks with tasklist whether obs64.exe is running."""
    try:
        out = subprocess.run(["tasklist", "/FI", "IMAGENAME eq obs64.exe", "/NH"],
                             capture_output=True, text=True, timeout=10).stdout
        return "obs64.exe" in out.lower()
    except Exception:
        return False


def connect_obs():
    """Connects to the OBS WebSocket, starting OBS if needed."""
    obs = _import_obsws()

    def try_connect():
        # obsws-python raises if the connection or authentication fails.
        return obs.ReqClient(host=OBS_HOST, port=OBS_PORT, password=OBS_PASSWORD, timeout=5)

    try:
        client = try_connect()
    except Exception as first_err:
        if _obs_is_running():
            raise WorkflowError(
                f"OBS is running but the WebSocket refuses the connection ({first_err}).\n"
                f"  -> Check OBS > Tools > WebSocket Server Settings: enabled, "
                f"port {OBS_PORT}, same password as in the settings (--setup)."
            )
        if not OBS_LAUNCH_IF_NEEDED:
            raise WorkflowError("OBS is not running (and starting it automatically is off).")
        if not OBS_EXE.is_file():
            raise WorkflowError(f"OBS is not running and obs64.exe was not found: {OBS_EXE}")

        log.info("OBS is not running: starting %s", OBS_EXE)
        # OBS must be started from its bin folder (otherwise "failed to find locale").
        subprocess.Popen([str(OBS_EXE), "--disable-shutdown-check"], cwd=str(OBS_EXE.parent))

        deadline = time.monotonic() + OBS_LAUNCH_TIMEOUT_S
        client = None
        while time.monotonic() < deadline:
            time.sleep(2)
            try:
                client = try_connect()
                break
            except Exception:
                log.info("  … waiting for the OBS WebSocket")
        if client is None:
            raise WorkflowError(
                f"Cannot reach the OBS WebSocket on {OBS_HOST}:{OBS_PORT} "
                f"after {OBS_LAUNCH_TIMEOUT_S} s. Is the WebSocket server enabled?"
            )

    version = client.get_version()
    log.info("Connected to OBS %s (obs-websocket %s)", version.obs_version, version.obs_web_socket_version)
    return client


def _wait_stop_key() -> None:
    """Blocks until S / Enter / Esc (or Ctrl+C), showing the elapsed time."""
    import msvcrt  # Windows only
    start = time.monotonic()
    log.info(">>> RECORDING — press [S], [Enter] or [Esc] to stop <<<")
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
    """Starts the OBS recording, waits for the stop key, returns the file path."""
    client = connect_obs()
    try:
        status = client.get_record_status()
        if status.output_active:
            raise WorkflowError("OBS is already recording. Stop that recording, then run again.")

        if OBS_SCENE:
            scenes = [s["sceneName"] for s in client.get_scene_list().scenes]
            if OBS_SCENE not in scenes:
                raise WorkflowError(f"OBS scene '{OBS_SCENE}' not found. Available scenes: {scenes}")
            client.set_current_program_scene(OBS_SCENE)
            log.info("Active OBS scene: %s", OBS_SCENE)

        if OBS_RECORD_DIR is not None:
            OBS_RECORD_DIR.mkdir(parents=True, exist_ok=True)
            try:
                # SetRecordDirectory: obs-websocket 5.3+ (OBS 30+) and a recent obsws-python.
                client.set_record_directory(str(OBS_RECORD_DIR))
                log.info("OBS recording folder: %s", OBS_RECORD_DIR)
            except Exception as err:
                log.warning("Cannot set the recording folder (%s): keeping the one set in OBS.", err)

        client.start_record()
        log.info("OBS recording started.")
        _wait_stop_key()

        log.info("Stopping the recording…")
        resp = client.stop_record()
        video = Path(resp.output_path)      # StopRecord returns the exact file path
        log.info("File recorded by OBS: %s", video)
    finally:
        try:
            client.disconnect()
        except Exception:
            pass

    wait_for_file_ready(video)
    if video.suffix.lower() == ".mkv":
        log.warning("The video is .mkv: REAPER reads .mp4/.mov better. "
                    "Tip: OBS > Output > Recording Format = Fragmented MP4 (or enable auto remux).")
    return video


# -----------------------------------------------------------------------------
# Object name
# -----------------------------------------------------------------------------
def _read_unreal_object_file() -> str | None:
    """Reads the name written by Unreal. Returns None if missing or unreadable."""
    if not UNREAL_OBJECT_FILE.is_file():
        return None
    try:
        data = json.loads(UNREAL_OBJECT_FILE.read_text(encoding="utf-8"))
        name = str(data.get("object_name", "")).strip()
    except Exception as err:
        log.warning("Unreadable Unreal file (%s): %s", UNREAL_OBJECT_FILE, err)
        return None
    if not name:
        return None

    age_h = (time.time() - UNREAL_OBJECT_FILE.stat().st_mtime) / 3600
    if age_h > UNREAL_OBJECT_MAX_AGE_H:
        answer = input(f"The name from Unreal ('{name}') is {age_h:.0f} h old. Use it? [y/N] ").strip().lower()
        if answer not in ("y", "yes"):
            return None
    return name


def resolve_object_name(cli_name: str | None) -> str:
    """Picks the name by priority: CLI > OBJECT_NAME > Unreal > prompt."""
    if cli_name:
        source, raw = "--object argument", cli_name
    elif OBJECT_NAME.strip():
        source, raw = "OBJECT_NAME variable", OBJECT_NAME
    else:
        raw = _read_unreal_object_file()
        source = f"Unreal file ({UNREAL_OBJECT_FILE})"
        if not raw:
            source = "prompt"
            raw = input("Name of the object you are working on in Unreal: ")
    log.info("Object name (%s): %s", source, raw)
    return sanitize_object_name(raw)


# -----------------------------------------------------------------------------
# REAPER project
# -----------------------------------------------------------------------------
def find_reaper() -> Path:
    """Finds reaper.exe: setting, then usual locations, then PATH."""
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
    raise WorkflowError(f"REAPER not found. Fix reaper.exe in the settings (--setup). Current: {REAPER_EXE}")


def create_project(object_name: str) -> tuple[Path, bool]:
    """Creates a unique project folder and returns (path of the .RPP, is_new_project).

    With a template: the template is copied to <Object>.RPP (the original is never modified).
    Without a template: no .RPP is written here; REAPER starts a new project and the
    Lua script saves it under this path.
    """
    if REAPER_TEMPLATE is not None and not REAPER_TEMPLATE.is_file():
        raise WorkflowError(f"REAPER template not found: {REAPER_TEMPLATE}\n"
                            f"  -> Fix it with --setup, or clear the field to start from a new project.")
    PROJECTS_DIR.mkdir(parents=True, exist_ok=True)

    # Unique name: Object, else Object_YYYYMMDD_HHMMSS (then _2, _3… as a last resort).
    base = object_name
    project_name = base
    if (PROJECTS_DIR / project_name).exists():
        project_name = f"{base}_{dt.datetime.now():%Y%m%d_%H%M%S}"
        n = 2
        while (PROJECTS_DIR / project_name).exists():
            project_name = f"{base}_{dt.datetime.now():%Y%m%d_%H%M%S}_{n}"
            n += 1
        log.warning("A project '%s' already exists: new name '%s'", base, project_name)

    project_dir = PROJECTS_DIR / project_name
    project_dir.mkdir(parents=True)          # fails if it exists: nothing can be overwritten
    rpp = project_dir / f"{project_name}.RPP"

    if REAPER_TEMPLATE is None:
        log.info("No template set: REAPER will start a new project, saved as %s", rpp)
        return rpp, True

    shutil.copy2(REAPER_TEMPLATE, rpp)
    log.info("Project created from the template: %s", rpp)
    return rpp, False


def prepare_video(video: Path, rpp: Path) -> Path:
    """Optionally copies the video into the project folder."""
    if not video.is_file():
        raise WorkflowError(f"Video file missing: {video}")
    if not COPY_VIDEO_TO_PROJECT:
        return video
    dest_dir = rpp.parent / "Video"
    dest_dir.mkdir(exist_ok=True)
    dest = dest_dir / f"{rpp.stem}_REF{video.suffix.lower()}"
    shutil.copy2(video, dest)
    log.info("Video copied into the project: %s", dest)
    return dest


# -----------------------------------------------------------------------------
# REAPER launch + import on the VIDEO track
# -----------------------------------------------------------------------------
def write_import_request(rpp: Path, video: Path, new_project: bool) -> Path:
    """Writes the import request read by the Lua script (fixed path under %APPDATA%)."""
    IMPORT_REQUEST_FILE.parent.mkdir(parents=True, exist_ok=True)
    IMPORT_REQUEST_FILE.write_text(
        f"PROJECT={rpp}\n"
        f"NEW_PROJECT={1 if new_project else 0}\n"
        f"VIDEO={video}\n"
        f"TRACK={video_track_name()}\n"
        f"POSITION=0\n"
        f"CREATED={int(time.time())}\n",
        encoding="utf-8",
    )
    log.info("Import request written: %s", IMPORT_REQUEST_FILE)
    return IMPORT_REQUEST_FILE


def launch_reaper(rpp: Path, new_project: bool) -> None:
    """Starts REAPER: opens the project (or a new one), then runs the import script.

    REAPER handles its arguments in order: the project is loaded (or -new creates
    one), then the .lua runs in it. The script saves the project at the end.
    """
    reaper = find_reaper()
    if not REAPER_IMPORT_SCRIPT.is_file():
        raise WorkflowError(f"Import ReaScript not found: {REAPER_IMPORT_SCRIPT}")

    cmd = [str(reaper)]
    if REAPER_USE_EXISTING_INSTANCE:
        cmd.append("-nonewinst")             # reuse a running instance if there is one
    cmd += ["-new"] if new_project else [str(rpp)]
    cmd.append(str(REAPER_IMPORT_SCRIPT))
    log.info("Starting REAPER: %s", " ".join(f'"{c}"' for c in cmd))
    subprocess.Popen(cmd, cwd=str(reaper.parent))
    log.info("REAPER started. The Lua script will put the video on '%s' at 0 s and save.",
             video_track_name())


# -----------------------------------------------------------------------------
# Main
# -----------------------------------------------------------------------------
def main() -> int:
    setup_logging()
    parser = argparse.ArgumentParser(description="OBS capture -> REAPER project for an Unreal object.")
    parser.add_argument("--object", "--objet", dest="object",
                        help="Object name (overrides everything else).")
    parser.add_argument("--video", help="Existing video: skips the OBS capture.")
    parser.add_argument("--setup", action="store_true",
                        help="Opens the settings window (template, folders, OBS…) and exits.")
    args = parser.parse_args()

    try:
        # --- Settings: window on request or on the first run ---
        has_config = load_config()
        if args.setup or not has_config:
            if not has_config:
                log.info("No settings found (%s): opening the settings window.", CONFIG_FILE)
            import setup_gui  # same folder as this script
            saved = setup_gui.run(sys.modules[__name__])
            if args.setup:
                return 0 if saved else 1
            if not saved:
                raise WorkflowError("Settings cancelled: nothing was started.")
        log.info("Settings: %s", CONFIG_FILE)

        # The name comes BEFORE the capture: a typo does not cost you the take.
        step(1, "Object name")
        object_name = resolve_object_name(args.object)

        step(2, "Video + audio capture with OBS")
        if args.video:
            video = Path(args.video)
            if not video.is_file():
                raise WorkflowError(f"Video file missing: {video}")
            log.info("OBS capture skipped, video given: %s", video)
        else:
            video = record_with_obs()

        step(3, "REAPER project")
        rpp, new_project = create_project(object_name)
        video_in_project = prepare_video(video, rpp)

        step(4, f"Open REAPER and import on the '{video_track_name()}' track")
        write_import_request(rpp, video_in_project, new_project)
        launch_reaper(rpp, new_project)

        log.info("")
        log.info("Done ✔  Project: %s", rpp)
        return 0

    except WorkflowError as err:
        log.error("%s", err)
    except KeyboardInterrupt:
        log.error("Interrupted by the user.")
    except Exception:
        log.exception("Unexpected error:")
    return 1


if __name__ == "__main__":
    sys.exit(main())


# =============================================================================
# UNREAL SNIPPET (optional) — run it in the editor (Output Log > Python, or an
# Editor Utility button) to publish the name of the current object:
#
#   import unreal, json, os, datetime
#   actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem).get_selected_level_actors()
#   assets = unreal.EditorUtilityLibrary.get_selected_assets()
#   name = actors[0].get_actor_label() if actors else (assets[0].get_name() if assets else "")
#   path = os.path.join(os.environ["LOCALAPPDATA"], "SoundRefCapture", "current_object.json")
#   os.makedirs(os.path.dirname(path), exist_ok=True)
#   with open(path, "w", encoding="utf-8") as f:
#       json.dump({"object_name": name, "timestamp": datetime.datetime.now().isoformat()}, f)
#   unreal.log(f"[SoundRefCapture] current object: {name}")
# =============================================================================
