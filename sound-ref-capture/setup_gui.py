# -*- coding: utf-8 -*-
"""
setup_gui.py — settings window for sound_ref_capture.py
=======================================================
Sets once and for all the REAPER template, the projects folder, the executables,
the OBS settings, etc. Values are saved in %APPDATA%\\SoundRefCapture\\config.json
(see CONFIG_FILE).

Start it with:
    python sound_ref_capture.py --setup        (recommended)
    python setup_gui.py                        (same thing)

No dependency: tkinter ships with Python on Windows.
"Read OBS scenes" connects to OBS with obs_client.py (no package to install).
"""

from __future__ import annotations

import tkinter as tk
from pathlib import Path
from tkinter import filedialog, messagebox, ttk


class SetupWindow:
    """Settings window. `app` is the sound_ref_capture module, already loaded.

    parent: open as a modal window over another window (e.g. the start window).
    """

    def __init__(self, app, parent=None):
        self.app = app
        self.parent = parent
        self.saved = False
        self.vars: dict[str, tk.Variable] = {}

        if parent is None:
            self.root = tk.Tk()
        else:
            self.root = tk.Toplevel(parent)
            self.root.transient(parent)
            self.root.attributes("-topmost", True)   # above the start window, which is topmost too
        self.root.title("SoundRef — Settings")
        self.root.resizable(True, False)
        self.root.minsize(720, 0)
        self.root.columnconfigure(0, weight=1)

        cfg = app.current_config()

        # --- REAPER -----------------------------------------------------------
        reaper = self._section("REAPER", 0)
        self._path_row(reaper, 0, "Template (.RPP)\n(empty = new project)", "REAPER_TEMPLATE", cfg,
                       kind="file",
                       filetypes=[("REAPER project", "*.rpp *.RPP"), ("All files", "*.*")])
        self._path_row(reaper, 1, "Projects folder", "PROJECTS_DIR", cfg, kind="dir")
        self._path_row(reaper, 2, "reaper.exe", "REAPER_EXE", cfg, kind="file",
                       filetypes=[("Program", "*.exe")])
        self._text_row(reaper, 3, f"Video track name\n(empty = {app.DEFAULT_VIDEO_TRACK_NAME})",
                       "VIDEO_TRACK_NAME", cfg)
        self._check_row(reaper, 4, "Copy the video into the project folder (Video subfolder)",
                        "COPY_VIDEO_TO_PROJECT", cfg)
        self._check_row(reaper, 5, "Open in the REAPER instance already running (if any)",
                        "REAPER_USE_EXISTING_INSTANCE", cfg)

        # --- OBS --------------------------------------------------------------
        obs = self._section("OBS Studio", 1)
        self._path_row(obs, 0, "obs64.exe", "OBS_EXE", cfg, kind="file",
                       filetypes=[("Program", "*.exe")])
        auto = self._check_row(obs, 1, "Read the WebSocket port and password from OBS (recommended)",
                               "OBS_AUTO_CONNECT", cfg)
        auto.configure(command=self._update_obs_state)
        self.obs_status = ttk.Label(obs, foreground="gray")
        self.obs_status.grid(row=2, column=0, columnspan=2, sticky="w", pady=(0, 4))
        self.enable_btn = ttk.Button(obs, text="Enable WebSocket in OBS", command=self._enable_websocket)
        self.enable_btn.grid(row=2, column=2, padx=(6, 0))
        self.manual_entries = [
            self._text_row(obs, 3, "WebSocket host", "OBS_HOST", cfg),
            self._text_row(obs, 4, "WebSocket port", "OBS_PORT", cfg, width=8),
            self._password_row(obs, 5, cfg),
        ]
        self._scene_row(obs, 6, cfg)
        self._path_row(obs, 7, "Recording folder\n(empty = OBS setting)", "OBS_RECORD_DIR",
                       cfg, kind="dir")
        self._check_row(obs, 8, "Start OBS automatically if it is not running",
                        "OBS_LAUNCH_IF_NEEDED", cfg)
        self._text_row(obs, 9, "Record/stop hotkey (global)\ne.g. ctrl+alt+s, f10", "STOP_HOTKEY", cfg)
        self._update_obs_state()

        # --- Unreal -----------------------------------------------------------
        ue = self._section("Unreal", 2)
        self._path_row(ue, 0, "Current object file\n(written by the Unreal snippet)",
                       "UNREAL_OBJECT_FILE", cfg, kind="save",
                       filetypes=[("JSON", "*.json")])

        # --- Bottom -----------------------------------------------------------
        bottom = ttk.Frame(self.root, padding=(10, 4, 10, 10))
        bottom.grid(row=3, column=0, sticky="ew")
        bottom.columnconfigure(0, weight=1)
        ttk.Label(bottom, text=f"Saved in: {app.CONFIG_FILE}", foreground="gray") \
            .grid(row=0, column=0, sticky="w")
        ttk.Button(bottom, text="Cancel", command=self.root.destroy).grid(row=0, column=1, padx=4)
        ttk.Button(bottom, text="Save", command=self._on_save).grid(row=0, column=2)

        self.root.bind("<Escape>", lambda _e: self.root.destroy())

    # ------------------------------------------------------------------ widgets
    def _section(self, title: str, row: int) -> ttk.LabelFrame:
        frame = ttk.LabelFrame(self.root, text=title, padding=8)
        frame.grid(row=row, column=0, sticky="ew", padx=10, pady=(10 if row == 0 else 4, 4))
        frame.columnconfigure(1, weight=1)
        return frame

    def _path_row(self, parent, row, label, key, cfg, kind, filetypes=None):
        """Row: label + field + Browse button (file, folder or file to create)."""
        var = tk.StringVar(value=cfg[key])
        self.vars[key] = var
        title = label.split("\n")[0]
        ttk.Label(parent, text=label).grid(row=row, column=0, sticky="w", padx=(0, 8), pady=2)
        ttk.Entry(parent, textvariable=var).grid(row=row, column=1, sticky="ew", pady=2)

        def browse():
            current = Path(var.get()) if var.get().strip() else None
            start = str(current.parent if current and kind != "dir" else current or "")
            if kind == "dir":
                chosen = filedialog.askdirectory(parent=self.root, initialdir=start or None, title=title)
            elif kind == "save":
                chosen = filedialog.asksaveasfilename(parent=self.root, initialdir=start or None,
                                                      initialfile=current.name if current else "",
                                                      filetypes=filetypes, title=title)
            else:
                chosen = filedialog.askopenfilename(parent=self.root, initialdir=start or None,
                                                    filetypes=filetypes, title=title)
            if chosen:
                var.set(str(Path(chosen)))     # Windows-style path

        ttk.Button(parent, text="Browse…", command=browse).grid(row=row, column=2, padx=(6, 0))

    def _text_row(self, parent, row, label, key, cfg, width=None):
        var = tk.StringVar(value=str(cfg[key]))
        self.vars[key] = var
        ttk.Label(parent, text=label).grid(row=row, column=0, sticky="w", padx=(0, 8), pady=2)
        entry = ttk.Entry(parent, textvariable=var, width=width or 30)
        entry.grid(row=row, column=1, sticky="w" if width else "ew", pady=2)
        return entry

    def _check_row(self, parent, row, label, key, cfg):
        var = tk.BooleanVar(value=bool(cfg[key]))
        self.vars[key] = var
        check = ttk.Checkbutton(parent, text=label, variable=var)
        check.grid(row=row, column=0, columnspan=3, sticky="w", pady=2)
        return check

    def _password_row(self, parent, row, cfg):
        var = tk.StringVar(value=cfg["OBS_PASSWORD"])
        self.vars["OBS_PASSWORD"] = var
        ttk.Label(parent, text="WebSocket password").grid(row=row, column=0, sticky="w",
                                                          padx=(0, 8), pady=2)
        entry = ttk.Entry(parent, textvariable=var, show="•", width=30)
        entry.grid(row=row, column=1, sticky="w", pady=2)
        show = tk.BooleanVar(value=False)
        ttk.Checkbutton(parent, text="Show", variable=show,
                        command=lambda: entry.configure(show="" if show.get() else "•")) \
            .grid(row=row, column=2, sticky="w", padx=(6, 0))
        return entry

    def _scene_row(self, parent, row, cfg):
        var = tk.StringVar(value=cfg["OBS_SCENE"])
        self.vars["OBS_SCENE"] = var
        ttk.Label(parent, text="Scene for 'whole OBS scene'\n(empty = current scene)").grid(
            row=row, column=0, sticky="w", padx=(0, 8), pady=2)
        self.scene_box = ttk.Combobox(parent, textvariable=var, width=40)
        self.scene_box.grid(row=row, column=1, sticky="w", pady=2)
        ttk.Button(parent, text="Read OBS scenes", command=self._load_scenes) \
            .grid(row=row, column=2, padx=(6, 0))

    # ---------------------------------------------------------------- OBS connection
    def _update_obs_state(self):
        """Shows what was found in OBS's settings; greys out the manual fields in automatic mode."""
        from obs_client import read_obs_websocket_settings
        auto = bool(self.vars["OBS_AUTO_CONNECT"].get())
        for entry in self.manual_entries:
            entry.configure(state="disabled" if auto else "normal")
        found = read_obs_websocket_settings()
        if found is None:
            text, can_enable = "OBS WebSocket settings not found (OBS 28+ needed): fill in the fields below.", True
        elif found["enabled"]:
            text, can_enable = f"Found in OBS: WebSocket server on, port {found['port']}.", False
        else:
            text, can_enable = "Found in OBS: the WebSocket server is OFF.", True
        self.obs_status.configure(text=text, foreground="gray" if not can_enable else "#b05000")
        if can_enable:
            self.enable_btn.grid()
        else:
            self.enable_btn.grid_remove()

    def _connection(self):
        """(host, port, password) from OBS's settings or from the fields, as currently shown."""
        if self.vars["OBS_AUTO_CONNECT"].get():
            from obs_client import read_obs_websocket_settings
            found = read_obs_websocket_settings()
            if found:
                return "localhost", found["port"], found["password"] if found["auth"] else ""
        return self.vars["OBS_HOST"].get().strip(), int(self.vars["OBS_PORT"].get()), self.vars["OBS_PASSWORD"].get()

    def _enable_websocket(self):
        """Turns the WebSocket server on in OBS's settings file (OBS must be closed)."""
        from obs_client import enable_obs_websocket
        if self.app._obs_is_running():
            messagebox.showwarning("OBS", "Close OBS first, then click this button again.\n\n"
                                   "(OBS rewrites its settings when it closes.)", parent=self.root)
            return
        try:
            found = enable_obs_websocket()
        except (OSError, ValueError) as err:
            messagebox.showerror("OBS", f"Cannot change OBS's settings: {err}\n\n"
                                 "Enable it in OBS: Tools > WebSocket Server Settings.", parent=self.root)
            return
        self.vars["OBS_AUTO_CONNECT"].set(True)
        self._update_obs_state()
        messagebox.showinfo("OBS", f"WebSocket server enabled (port {found['port']}).\n"
                            "It starts with OBS next time.", parent=self.root)

    # ---------------------------------------------------------------- actions
    def _load_scenes(self):
        """Connects to OBS with the values typed in (even unsaved) and lists the scenes.
        Also works as a connection test."""
        from obs_client import OBSClient
        try:
            host, port, password = self._connection()
            client = OBSClient(host=host, port=port, password=password, timeout=5)
        except Exception as err:
            messagebox.showerror(
                "OBS", f"Cannot connect: {err}\n\nIs OBS running, with the WebSocket server "
                       f"enabled (Tools > WebSocket Server Settings)?",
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
        scenes.reverse()                       # OBS lists scenes bottom to top
        self.scene_box["values"] = scenes
        if scenes and self.vars["OBS_SCENE"].get() not in scenes:
            self.scene_box.set(scenes[0])
        messagebox.showinfo("OBS", f"Connected to OBS {version}.\n{len(scenes)} scene(s) found.",
                            parent=self.root)

    def _collect(self) -> dict:
        return {key: var.get() for key, var in self.vars.items()}

    def _validate(self, data: dict) -> bool:
        """Checks the settings. Errors block saving; warnings ask for confirmation."""
        errors, warnings = [], []

        tpl_text = data["REAPER_TEMPLATE"].strip()
        tpl = Path(tpl_text) if tpl_text else None     # empty = new project
        if tpl is not None:
            if not tpl.is_file():
                errors.append("REAPER template: file not found (clear the field to use a new project).")
            elif tpl.suffix.lower() != ".rpp":
                errors.append("REAPER template: not a .RPP file.")

        proj = data["PROJECTS_DIR"].strip()
        if not proj:
            errors.append("Projects folder: required.")
        elif tpl is not None and Path(proj).resolve() == tpl.parent.resolve():
            warnings.append("The projects folder is the template's folder.")

        if not Path(data["REAPER_EXE"].strip() or "_").is_file():
            errors.append("reaper.exe: file not found.")

        try:
            if not 1 <= int(data["OBS_PORT"]) <= 65535:
                raise ValueError
        except ValueError:
            errors.append("WebSocket port: a number between 1 and 65535.")

        try:
            import capture_ui
            capture_ui.parse_hotkey(data["STOP_HOTKEY"])
        except ValueError as err:
            errors.append(f"Record/stop hotkey: {err}.")

        if data["OBS_LAUNCH_IF_NEEDED"] and not Path(data["OBS_EXE"].strip() or "_").is_file():
            warnings.append("obs64.exe not found: OBS cannot be started automatically.")
        if not data["OBS_AUTO_CONNECT"] and data["OBS_PASSWORD"] in ("", "CHANGE_ME"):
            warnings.append("WebSocket password empty or unchanged.")

        if errors:
            messagebox.showerror("Settings", "\n".join(f"• {e}" for e in errors), parent=self.root)
            return False

        # Create the projects folder if it does not exist.
        proj_path = Path(proj)
        if not proj_path.is_dir():
            if not messagebox.askyesno("Settings",
                                       f"The projects folder does not exist:\n{proj_path}\n\nCreate it?",
                                       parent=self.root):
                return False
            try:
                proj_path.mkdir(parents=True, exist_ok=True)
            except OSError as err:
                messagebox.showerror("Settings", f"Cannot create the folder: {err}", parent=self.root)
                return False

        if warnings:
            return messagebox.askyesno("Settings",
                                       "\n".join(f"• {w}" for w in warnings) + "\n\nSave anyway?",
                                       parent=self.root)
        return True

    def _on_save(self):
        data = self._collect()
        if not self._validate(data):
            return
        data["OBS_PORT"] = int(data["OBS_PORT"])
        for key in ("REAPER_TEMPLATE", "PROJECTS_DIR", "REAPER_EXE", "OBS_EXE",
                    "OBS_RECORD_DIR", "UNREAL_OBJECT_FILE", "VIDEO_TRACK_NAME", "OBS_HOST",
                    "STOP_HOTKEY"):
            data[key] = data[key].strip()
        try:
            self.app.save_config(data)
        except OSError as err:
            messagebox.showerror("Settings", f"Cannot write the settings: {err}", parent=self.root)
            return
        self.saved = True
        self.root.destroy()

    def show(self) -> bool:
        if self.parent is None:
            self.root.mainloop()
        else:
            self.root.grab_set()                     # modal: the start window waits
            self.root.focus_force()
            self.parent.wait_window(self.root)
        return self.saved


def run(app, parent=None) -> bool:
    """Opens the window. Returns True if the settings were saved."""
    return SetupWindow(app, parent).show()


if __name__ == "__main__":
    import sys
    import sound_ref_capture as app

    app.setup_logging()
    app.load_config()
    sys.exit(0 if run(app) else 1)
