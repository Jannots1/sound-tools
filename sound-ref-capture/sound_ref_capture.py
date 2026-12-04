# -*- coding: utf-8 -*-
"""
sound_ref_capture.py
====================
Automates the "reference video -> REAPER project" workflow for an Unreal object:

  1. Start window: asks for the object name (shows the REAPER project path) and
     what to capture: an Unreal window (OBS scene set up automatically) or a
     whole OBS scene.
  2. Drives OBS Studio (obs-websocket v5): starts recording; stops with the
     always-on-top REC window, the global hotkey (Ctrl+Alt+S by default), or
     in OBS itself; gets the path of the recorded file.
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
    No package to install: obs_client.py talks to obs-websocket v5 (OBS 28 and later).
    Colleagues can use SoundRef_Capture.exe (built with build_exe.bat) and need no Python.

Usage
-----
    python sound_ref_capture.py --setup             # settings window (saved permanently)
    python sound_ref_capture.py                     # start window (name prefilled from Unreal)
    python sound_ref_capture.py --object "Door_Metal_Heavy"           # name prefilled
    python sound_ref_capture.py --object Lamp --no-dialog            # no window at start
    python sound_ref_capture.py --video "D:\\Captures\\clip.mp4"      # skip OBS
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
OBS_PASSWORD = ""                  # same place ("" if authentication is disabled)
# Read the WebSocket port and password from OBS's own settings (no copy-paste).
OBS_AUTO_CONNECT = True
OBS_LAUNCH_IF_NEEDED = True        # start OBS if it does not answer
OBS_LAUNCH_TIMEOUT_S = 30          # max wait for the WebSocket after starting OBS
# Scene used by the "whole OBS scene" capture choice. "" = keep the current scene.
OBS_SCENE = ""
# Scene and source the script creates in OBS to record only the Unreal window
# (Window Capture, Windows 10 capture method). The global Desktop Audio is recorded too.
OBS_UNREAL_SCENE = "SoundRef - Unreal Window"
OBS_UNREAL_SOURCE = "SoundRef Unreal Window"
# Recording folder forced on OBS. None = keep the one set in OBS.
OBS_RECORD_DIR: Path | None = None
# Global record/stop hotkey (works while Unreal has the focus, and from a Stream Deck
# Hotkey action): starts the recording from the start window, stops it from the REC window.
STOP_HOTKEY = "ctrl+alt+s"

# --- REAPER ------------------------------------------------------------------
REAPER_EXE = Path(r"C:\Program Files\REAPER (x64)\reaper.exe")
# Project template (.RPP), never modified. None = new project with REAPER's defaults.
REAPER_TEMPLATE: Path | None = None
PROJECTS_DIR = Path.home() / "Documents" / "REAPER Media" / "Objects"
# Lua ReaScript that imports the video. Installed by ReaPack next to this script
# (Scripts/sound-tools/Video); in a clone of the repository it is in reaper/.
# Frozen .exe (PyInstaller): the files installed next to it are next to sys.executable.
_HERE = Path(sys.executable if getattr(sys, "frozen", False) else __file__).resolve().parent
REAPER_IMPORT_SCRIPT = next(
    (p for p in (_HERE / "SoundRef_Import_Reference_Video.lua",
                 _HERE.parent / "reaper" / "SoundRef_Import_Reference_Video.lua") if p.is_file()),
    _HERE / "SoundRef_Import_Reference_Video.lua")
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
    "OBS_AUTO_CONNECT": "bool",
    "OBS_HOST": "str",
    "OBS_PORT": "int",
    "OBS_PASSWORD": "str",
    "OBS_SCENE": "str",
    "OBS_RECORD_DIR": "path_opt",
    "OBS_LAUNCH_IF_NEEDED": "bool",
    "STOP_HOTKEY": "str",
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
LOG_FILE = APP_DATA_DIR / "soundref.log"


def setup_logging() -> None:
    """Readable log: time, level, message. Console when there is one (not in the .exe),
    and always LOG_FILE (last run only), so errors can be read afterwards."""
    handlers: list[logging.Handler] = []
    if sys.stderr is not None:
        handlers.append(logging.StreamHandler())
    try:
        APP_DATA_DIR.mkdir(parents=True, exist_ok=True)
        handlers.append(logging.FileHandler(LOG_FILE, mode="w", encoding="utf-8"))
    except OSError:
        pass
    logging.basicConfig(
        level=logging.INFO,
        format="%(asctime)s  %(levelname)-7s %(message)s",
        datefmt="%H:%M:%S",
        handlers=handlers or [logging.NullHandler()],
    )


def show_error(message: str) -> None:
    """Error window for the .exe, which has no console to show the log."""
    if sys.stderr is not None:
        return
    try:
        import tkinter as tk
        from tkinter import messagebox
        root = tk.Tk()
        root.withdraw()
        messagebox.showerror("SoundRef", f"{message}\n\nLog: {LOG_FILE}", parent=root)
        root.destroy()
    except Exception:
        pass


def step(num: int, title: str) -> None:
    """Prints a step banner."""
    log.info("")
    log.info("=" * 70)
    log.info("STEP %d — %s", num, title)
    log.info("=" * 70)


def video_track_name() -> str:
    """Name of the video track; empty setting = DEFAULT_VIDEO_TRACK_NAME."""
    return (VIDEO_TRACK_NAME or "").strip() or DEFAULT_VIDEO_TRACK_NAME


def sanitize_object_name(raw: str, quiet: bool = False) -> str:
    """Makes a name usable as a Windows file/folder name (quiet = no log line).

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

    if cleaned != name and not quiet:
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
def _obs_is_running() -> bool:
    """Checks with tasklist whether obs64.exe is running."""
    try:
        out = subprocess.run(["tasklist", "/FI", "IMAGENAME eq obs64.exe", "/NH"],
                             capture_output=True, text=True, timeout=10).stdout
        return "obs64.exe" in out.lower()
    except Exception:
        return False


def obs_connection() -> tuple[str, int, str]:
    """(host, port, password) to use: read from OBS's own settings when OBS_AUTO_CONNECT is on."""
    if OBS_AUTO_CONNECT:
        from obs_client import read_obs_websocket_settings
        found = read_obs_websocket_settings()
        if found:
            if not found["enabled"]:
                raise WorkflowError("The WebSocket server is off in OBS.\n"
                                    "  -> Settings… > Enable WebSocket in OBS (OBS must be closed), "
                                    "or OBS > Tools > WebSocket Server Settings > Enable.")
            return "localhost", found["port"], found["password"] if found["auth"] else ""
        log.warning("OBS WebSocket settings not found: using the port and password from the settings.")
    return OBS_HOST, OBS_PORT, OBS_PASSWORD


def connect_obs():
    """Connects to the OBS WebSocket, starting OBS if needed."""
    from obs_client import OBSClient

    def try_connect():
        host, port, password = obs_connection()
        return OBSClient(host=host, port=port, password=password, timeout=5)

    try:
        client = try_connect()
    except Exception as first_err:
        if _obs_is_running():
            raise WorkflowError(
                f"OBS is running but the WebSocket refuses the connection ({first_err}).\n"
                f"  -> Check OBS > Tools > WebSocket Server Settings (enabled), "
                f"and the OBS connection in Settings…."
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
                f"Cannot reach the OBS WebSocket "
                f"after {OBS_LAUNCH_TIMEOUT_S} s. Is the WebSocket server enabled?"
            )

    version = client.get_version()
    log.info("Connected to OBS %s (obs-websocket %s)", version.obs_version, version.obs_web_socket_version)
    return client


def _setup_unreal_window_scene(client, window: dict) -> str:
    """Creates/updates the OBS scene that records only the given Unreal window.

    Scene OBS_UNREAL_SCENE holds one Window Capture source (OBS_UNREAL_SOURCE),
    retargeted to the current Unreal window on every run and fitted to the canvas.
    The global Desktop Audio source is recorded in every scene, so the sound comes too.
    """
    import capture_ui
    window_setting = capture_ui.obs_window_string(window)
    settings = {"window": window_setting, "method": 2,      # 2 = Windows 10 (1903+) capture: works with GPU windows
                "client_area": True, "cursor": False}

    scenes = [s["sceneName"] for s in client.get_scene_list().scenes]
    if OBS_UNREAL_SCENE not in scenes:
        client.create_scene(OBS_UNREAL_SCENE)
        log.info("OBS scene created: %s", OBS_UNREAL_SCENE)

    inputs = [i["inputName"] for i in client.get_input_list().inputs]
    if OBS_UNREAL_SOURCE not in inputs:
        client.create_input(OBS_UNREAL_SCENE, OBS_UNREAL_SOURCE, "window_capture", settings, True)
        log.info("OBS source created: %s", OBS_UNREAL_SOURCE)
    else:
        client.set_input_settings(OBS_UNREAL_SOURCE, settings, True)
        items = [i["sourceName"] for i in client.get_scene_item_list(OBS_UNREAL_SCENE).scene_items]
        if OBS_UNREAL_SOURCE not in items:
            client.create_scene_item(OBS_UNREAL_SCENE, OBS_UNREAL_SOURCE, True)

    # Fit the window into the canvas (keeps the aspect ratio, centred).
    video = client.get_video_settings()
    item_id = client.get_scene_item_id(OBS_UNREAL_SCENE, OBS_UNREAL_SOURCE).scene_item_id
    client.set_scene_item_enabled(OBS_UNREAL_SCENE, item_id, True)
    client.set_scene_item_transform(OBS_UNREAL_SCENE, item_id, {
        "positionX": 0, "positionY": 0, "alignment": 5,          # top-left
        "boundsType": "OBS_BOUNDS_SCALE_INNER", "boundsAlignment": 0,
        "boundsWidth": video.base_width, "boundsHeight": video.base_height,
    })
    log.info("Capturing the Unreal window: %s", window["title"])
    return OBS_UNREAL_SCENE


def _newest_recording(folder: str, since: float) -> Path:
    """Most recent video file in the OBS recording folder, written after `since`."""
    exts = {".mkv", ".mp4", ".mov", ".flv", ".ts", ".m3u8", ".hybrid_mp4"}
    files = [p for p in Path(folder).glob("*") if p.suffix.lower() in exts and p.stat().st_mtime >= since]
    if not files:
        raise WorkflowError(f"Recording stopped in OBS, but no new video was found in {folder}")
    return max(files, key=lambda p: p.stat().st_mtime)


def record_with_obs(object_name: str, capture: dict) -> Path:
    """Records with OBS until Stop (REC window, hotkey, or OBS itself). Returns the file path.

    capture = {"type": "window", "window": {...}}  -> only that Unreal window
            | {"type": "scene"}                     -> the whole OBS_SCENE (or the current scene)
    """
    import capture_ui
    client = connect_obs()
    previous_scene = None
    try:
        status = client.get_record_status()
        if status.output_active:
            raise WorkflowError("OBS is already recording. Stop that recording, then run again.")

        previous_scene = client.get_current_program_scene().current_program_scene_name
        if capture["type"] == "window":
            scene = _setup_unreal_window_scene(client, capture["window"])
        else:
            scene = OBS_SCENE or previous_scene
            scenes = [s["sceneName"] for s in client.get_scene_list().scenes]
            if scene not in scenes:
                raise WorkflowError(f"OBS scene '{scene}' not found. Available scenes: {scenes}")
        if scene != previous_scene:
            client.set_current_program_scene(scene)
        log.info("Active OBS scene: %s", scene)

        if OBS_RECORD_DIR is not None:
            OBS_RECORD_DIR.mkdir(parents=True, exist_ok=True)
            try:
                # SetRecordDirectory: obs-websocket 5.3+ (OBS 30+).
                client.set_record_directory(str(OBS_RECORD_DIR))
                log.info("OBS recording folder: %s", OBS_RECORD_DIR)
            except Exception as err:
                log.warning("Cannot set the recording folder (%s): keeping the one set in OBS.", err)

        started = time.time()
        client.start_record()
        log.info("OBS recording started. Stop it with the REC window, %s, or in OBS.", STOP_HOTKEY.upper())
        try:
            reason = capture_ui.wait_for_stop(
                object_name, STOP_HOTKEY,
                stopped_elsewhere=lambda: not client.get_record_status().output_active, log=log)
        except KeyboardInterrupt:
            reason = "button"

        if reason == "external":
            log.info("Recording stopped in OBS.")
            time.sleep(1.0)
            video = _newest_recording(client.get_record_directory().record_directory, started - 2)
        else:
            log.info("Stopping the recording…")
            video = Path(client.stop_record().output_path)   # StopRecord returns the exact file path
        log.info("File recorded by OBS: %s", video)
    finally:
        if previous_scene:
            try:
                if client.get_current_program_scene().current_program_scene_name != previous_scene:
                    client.set_current_program_scene(previous_scene)   # give OBS back as it was
            except Exception:
                pass
        try:
            client.disconnect()
        except Exception:
            pass

    wait_for_file_ready(video)
    return video


# -----------------------------------------------------------------------------
# Object name
# -----------------------------------------------------------------------------
def default_object_name() -> str:
    """Name to prefill: OBJECT_NAME, else the Unreal file if recent, else ""."""
    if OBJECT_NAME.strip():
        return OBJECT_NAME.strip()
    if not UNREAL_OBJECT_FILE.is_file():
        return ""
    try:
        data = json.loads(UNREAL_OBJECT_FILE.read_text(encoding="utf-8"))
        name = str(data.get("object_name", "")).strip()
    except Exception as err:
        log.warning("Unreadable Unreal file (%s): %s", UNREAL_OBJECT_FILE, err)
        return ""
    age_h = (time.time() - UNREAL_OBJECT_FILE.stat().st_mtime) / 3600
    return name if age_h <= UNREAL_OBJECT_MAX_AGE_H else ""


def project_preview(raw_name: str) -> str:
    """Text shown under the name field: the REAPER project that will be created."""
    try:
        name = sanitize_object_name(raw_name, quiet=True)
    except WorkflowError as err:
        return str(err)
    final = unique_project_name(name)
    text = f"REAPER project: {PROJECTS_DIR / final / (final + '.RPP')}"
    if final != name:
        text += "\n(a project with this name exists: a date and time are added)"
    return text


# -----------------------------------------------------------------------------
# Detection of this machine's REAPER and OBS (defaults before the first setup)
# -----------------------------------------------------------------------------
_DETECTED: dict[str, Path] = {}


def _registry_default(subkey: str) -> str | None:
    """(Default) value of HKLM/HKCU\\<subkey>, 64- or 32-bit view; None if absent."""
    try:
        import winreg
    except ImportError:
        return None
    for root in (winreg.HKEY_LOCAL_MACHINE, winreg.HKEY_CURRENT_USER):
        for view in (winreg.KEY_WOW64_64KEY, winreg.KEY_WOW64_32KEY):
            try:
                with winreg.OpenKey(root, subkey, 0, winreg.KEY_READ | view) as key:
                    value, _ = winreg.QueryValueEx(key, "")
                    if value:
                        return str(value)
            except OSError:
                continue
    return None


def detect_defaults(reaper_exe: str | None = None, reaper_resource: str | None = None) -> None:
    """Sets REAPER_EXE, PROJECTS_DIR and OBS_EXE from this machine.

    Called before the settings file is read, so saved settings still win.
    reaper_exe / reaper_resource: given by the REAPER action that starts the tool.
    """
    global REAPER_EXE, PROJECTS_DIR, OBS_EXE
    exe = Path(reaper_exe) if reaper_exe else None
    if not (exe and exe.is_file()):
        install = _registry_default(r"SOFTWARE\REAPER")
        exe = Path(install) / "reaper.exe" if install else None
    if exe and exe.is_file():
        REAPER_EXE = _DETECTED["reaper"] = exe

    # REAPER's default save path (Preferences > Paths) for the projects folder.
    resource = Path(reaper_resource) if reaper_resource else \
        Path(os.environ.get("APPDATA", str(Path.home()))) / "REAPER"
    try:
        ini = (resource / "reaper.ini").read_text(encoding="utf-8", errors="replace")
        m = re.search(r"^defsavepath=(.+)$", ini, re.M)
        if m and m.group(1).strip():
            PROJECTS_DIR = Path(m.group(1).strip())
    except OSError:
        pass

    obs_dir = _registry_default(r"SOFTWARE\OBS Studio")
    if obs_dir and (Path(obs_dir) / "bin" / "64bit" / "obs64.exe").is_file():
        OBS_EXE = Path(obs_dir) / "bin" / "64bit" / "obs64.exe"


# -----------------------------------------------------------------------------
# REAPER project
# -----------------------------------------------------------------------------
def find_reaper() -> Path:
    """Finds reaper.exe: setting, then the detected one, usual locations, then PATH."""
    candidates = [
        REAPER_EXE,
        *_DETECTED.values(),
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


def unique_project_name(base: str) -> str:
    """Object, else Object_YYYYMMDD_HHMMSS (then _2, _3… as a last resort)."""
    if not (PROJECTS_DIR / base).exists():
        return base
    stamp = f"{dt.datetime.now():%Y%m%d_%H%M%S}"
    name, n = f"{base}_{stamp}", 2
    while (PROJECTS_DIR / name).exists():
        name, n = f"{base}_{stamp}_{n}", n + 1
    return name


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

    project_name = unique_project_name(object_name)
    if project_name != object_name:
        log.warning("A project '%s' already exists: new name '%s'", object_name, project_name)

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
                        help="Object name, prefilled in the start window.")
    parser.add_argument("--video", help="Existing video: skips the OBS capture.")
    parser.add_argument("--no-dialog", action="store_true",
                        help="No start window: uses --object and the main Unreal window.")
    parser.add_argument("--setup", action="store_true",
                        help="Opens the settings window (template, folders, OBS…) and exits.")
    parser.add_argument("--reaper-exe", help="reaper.exe of the REAPER that started the tool.")
    parser.add_argument("--reaper-resource", help="REAPER resource folder (where reaper.ini is).")
    args = parser.parse_args()

    try:
        # --- Settings: detected defaults, then the saved settings, then the window if needed ---
        detect_defaults(args.reaper_exe, args.reaper_resource)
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
        step(1, "Object name and capture target")
        if args.video and not Path(args.video).is_file():
            raise WorkflowError(f"Video file missing: {args.video}")
        if args.no_dialog:
            if not args.object:
                raise WorkflowError("--no-dialog needs --object.")
            object_name = sanitize_object_name(args.object)
            import capture_ui
            windows = [] if args.video else capture_ui.list_unreal_windows()
            capture = {"type": "window", "window": windows[0]} if windows else {"type": "scene"}
        else:
            import capture_ui
            import setup_gui

            def scene_label() -> str:
                return f"Whole OBS scene: {OBS_SCENE}" if OBS_SCENE else "Whole OBS scene (current scene)"

            def open_settings(parent):
                # Settings window over the start window; saving updates this module's settings.
                if not setup_gui.run(sys.modules[__name__], parent):
                    return None
                return {"scene_label": scene_label(), "hotkey_text": STOP_HOTKEY}

            session = capture_ui.ask_session(args.object or default_object_name(), project_preview,
                                             scene_label(), with_capture=not args.video,
                                             hotkey_text=STOP_HOTKEY, log=log,
                                             open_settings=open_settings)
            if session is None:
                raise WorkflowError("Cancelled: nothing was recorded.")
            object_name = sanitize_object_name(session["name"])
            capture = session["capture"]
        log.info("Object name: %s", object_name)

        step(2, "Video + audio capture with OBS")
        if args.video:
            video = Path(args.video)
            log.info("OBS capture skipped, video given: %s", video)
        else:
            video = record_with_obs(object_name, capture)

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
        if "cancelled" not in str(err).lower():
            show_error(str(err))
    except KeyboardInterrupt:
        log.error("Interrupted by the user.")
    except Exception as err:
        log.exception("Unexpected error:")
        show_error(f"Unexpected error: {err}")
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
