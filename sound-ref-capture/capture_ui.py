# -*- coding: utf-8 -*-
"""
capture_ui.py — small windows used during a capture session (Windows only)
==========================================================================
- list_unreal_windows(): finds the visible Unreal Editor windows.
- obs_window_string(): builds the "window" setting of an OBS Window Capture source.
- ask_session(): asks for the object name, shows the REAPER project path, and lets
  you pick what to capture (an Unreal window or a whole OBS scene).
- wait_for_stop(): always-on-top REC window with a timer and a Stop button, plus a
  global hotkey that works while Unreal has the focus.

No dependency: tkinter and ctypes ship with Python on Windows.
"""

from __future__ import annotations

import ctypes
import ctypes.wintypes as wt
import threading
import time
import tkinter as tk
from tkinter import ttk

_user32 = ctypes.windll.user32
_kernel32 = ctypes.windll.kernel32

# -----------------------------------------------------------------------------
# Unreal windows
# -----------------------------------------------------------------------------
UNREAL_EXES = ("unrealeditor.exe", "ue4editor.exe")


def _process_exe(pid: int) -> str:
    """Executable file name of a process ("" if it cannot be read)."""
    handle = _kernel32.OpenProcess(0x1000, False, pid)   # PROCESS_QUERY_LIMITED_INFORMATION
    if not handle:
        return ""
    try:
        buf = ctypes.create_unicode_buffer(1024)
        size = wt.DWORD(len(buf))
        if _kernel32.QueryFullProcessImageNameW(handle, 0, buf, ctypes.byref(size)):
            return buf.value.rsplit("\\", 1)[-1]
        return ""
    finally:
        _kernel32.CloseHandle(handle)


def list_unreal_windows() -> list[dict]:
    """Visible, titled top-level windows of the Unreal Editor, main editor window first."""
    found: list[dict] = []

    @ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
    def callback(hwnd, _lparam):
        if not _user32.IsWindowVisible(hwnd) or _user32.IsIconic(hwnd):
            return True
        length = _user32.GetWindowTextLengthW(hwnd)
        if length == 0:
            return True
        title = ctypes.create_unicode_buffer(length + 1)
        _user32.GetWindowTextW(hwnd, title, length + 1)
        cls = ctypes.create_unicode_buffer(256)
        _user32.GetClassNameW(hwnd, cls, 256)
        pid = wt.DWORD()
        _user32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
        exe = _process_exe(pid.value)
        if exe.lower() in UNREAL_EXES:
            rect = wt.RECT()
            _user32.GetWindowRect(hwnd, ctypes.byref(rect))
            found.append({
                "title": title.value, "class": cls.value, "exe": exe,
                "area": max(0, rect.right - rect.left) * max(0, rect.bottom - rect.top),
            })
        return True

    _user32.EnumWindows(callback, 0)
    # Main editor window first ("<Project> - Unreal Editor"), then the largest.
    found.sort(key=lambda w: ("Unreal Editor" not in w["title"], -w["area"]))
    return found


def obs_window_string(win: dict) -> str:
    """OBS Window Capture "window" setting: "title:class:exe", with # and : encoded like OBS."""
    def enc(s: str) -> str:
        return s.replace("#", "#22").replace(":", "#3A")
    return f"{enc(win['title'])}:{enc(win['class'])}:{enc(win['exe'])}"


# -----------------------------------------------------------------------------
# Global hotkey
# -----------------------------------------------------------------------------
_MODS = {"alt": 0x1, "ctrl": 0x2, "control": 0x2, "shift": 0x4, "win": 0x8}
_NAMED_KEYS = {"pause": 0x13, "scrolllock": 0x91, "insert": 0x2D, "home": 0x24, "end": 0x23,
               "pageup": 0x21, "pagedown": 0x22, "space": 0x20}
_MOD_NOREPEAT = 0x4000
_WM_HOTKEY = 0x0312
_WM_QUIT = 0x0012


def parse_hotkey(text: str) -> tuple[int, int]:
    """'ctrl+alt+s' -> (modifiers, virtual key). Raises ValueError if invalid."""
    parts = [p.strip().lower() for p in (text or "").split("+") if p.strip()]
    if not parts:
        raise ValueError("empty hotkey")
    *mods, key = parts
    modifiers = 0
    for m in mods:
        if m not in _MODS:
            raise ValueError(f"unknown modifier '{m}' (use ctrl, alt, shift, win)")
        modifiers |= _MODS[m]
    if len(key) == 1 and key.isalnum():
        vk = ord(key.upper())
    elif key.startswith("f") and key[1:].isdigit() and 1 <= int(key[1:]) <= 24:
        vk = 0x70 + int(key[1:]) - 1
    elif key in _NAMED_KEYS:
        vk = _NAMED_KEYS[key]
    else:
        raise ValueError(f"unknown key '{key}' (letter, digit, F1-F24, pause, scrolllock…)")
    return modifiers, vk


class GlobalHotkey(threading.Thread):
    """Registers a system-wide hotkey in its own thread; `pressed` is set when it fires."""

    def __init__(self, text: str):
        super().__init__(daemon=True)
        self.modifiers, self.vk = parse_hotkey(text)
        self.pressed = threading.Event()
        self.ready = threading.Event()
        self.ok = False
        self._tid = 0

    def run(self):
        self._tid = _kernel32.GetCurrentThreadId()
        self.ok = bool(_user32.RegisterHotKey(None, 1, self.modifiers | _MOD_NOREPEAT, self.vk))
        self.ready.set()
        if not self.ok:
            return
        msg = wt.MSG()
        while _user32.GetMessageW(ctypes.byref(msg), None, 0, 0) > 0:
            if msg.message == _WM_HOTKEY:
                self.pressed.set()
        _user32.UnregisterHotKey(None, 1)

    def start_and_wait(self) -> bool:
        self.start()
        self.ready.wait(2)
        return self.ok

    def stop(self):
        """Unregisters the hotkey and waits for the thread, so it can be registered again."""
        if self._tid and self.ok:
            _user32.PostThreadMessageW(self._tid, _WM_QUIT, 0, 0)
            self.join(2)


def _start_hotkey(text: str, log=None):
    """Starts a GlobalHotkey, or returns None (invalid or already used: logged)."""
    try:
        hotkey = GlobalHotkey(text)
    except ValueError as err:
        if log:
            log.warning("Invalid record/stop hotkey '%s' (%s): use the buttons.", text, err)
        return None
    if hotkey.start_and_wait():
        return hotkey
    if log:
        log.warning("Hotkey %s is already used by another program: use the buttons.", text)
    return None


# -----------------------------------------------------------------------------
# Session dialog: object name + what to capture
# -----------------------------------------------------------------------------
def ask_session(default_name: str, preview_path, scene_label: str, with_capture: bool = True,
                hotkey_text: str = "", log=None, open_settings=None):
    """Asks for the object name (and the capture target). Returns a dict or None if cancelled.

    preview_path(name) -> str : text shown under the name (REAPER project path or error).
    scene_label              : label of the "whole OBS scene" choice.
    hotkey_text              : global hotkey that presses "Start recording" (e.g. from a Stream Deck).
    open_settings(parent)    : opens the settings window over this one; returns None if nothing
                               was saved, else {"scene_label": str, "hotkey_text": str}.
    Result: {"name": str, "capture": {"type": "window", "window": dict} | {"type": "scene"}}
    """
    result: dict | None = None
    state = {"scene_label": scene_label, "hotkey_text": hotkey_text, "settings_open": False}
    hotkey = _start_hotkey(hotkey_text, log) if hotkey_text and with_capture else None
    root = tk.Tk()
    root.title("SoundRef — New capture")
    root.resizable(True, False)
    root.minsize(560, 0)
    root.attributes("-topmost", True)
    frame = ttk.Frame(root, padding=12)
    frame.grid(sticky="nsew")
    root.columnconfigure(0, weight=1)
    frame.columnconfigure(1, weight=1)

    ttk.Label(frame, text="Object name").grid(row=0, column=0, sticky="w", padx=(0, 8))
    name_var = tk.StringVar(value=default_name)
    name_entry = ttk.Entry(frame, textvariable=name_var)
    name_entry.grid(row=0, column=1, columnspan=2, sticky="ew")
    preview = ttk.Label(frame, foreground="gray", wraplength=520, justify="left")
    preview.grid(row=1, column=1, columnspan=2, sticky="w", pady=(2, 8))

    def update_preview(*_):
        preview.configure(text=preview_path(name_var.get()))
    name_var.trace_add("write", update_preview)
    update_preview()

    choices: list[dict] = []
    capture_var = tk.StringVar()
    box = None
    if with_capture:
        ttk.Label(frame, text="Capture").grid(row=2, column=0, sticky="w", padx=(0, 8))
        box = ttk.Combobox(frame, textvariable=capture_var, state="readonly")
        box.grid(row=2, column=1, sticky="ew")

    def refresh():
        if box is None:
            return
        previous = capture_var.get()
        choices.clear()
        for w in list_unreal_windows():
            choices.append({"label": f"Unreal window: {w['title']}",
                            "capture": {"type": "window", "window": w}})
        choices.append({"label": state["scene_label"], "capture": {"type": "scene"}})
        labels = [c["label"] for c in choices]
        box["values"] = labels
        box.current(labels.index(previous) if previous in labels else 0)

    if with_capture:
        refresh()
        ttk.Button(frame, text="Refresh", command=refresh).grid(row=2, column=2, padx=(6, 0))

    buttons = ttk.Frame(frame)
    buttons.grid(row=3, column=0, columnspan=3, sticky="ew", pady=(12, 0))
    buttons.columnconfigure(1, weight=1)

    def on_ok(*_):
        nonlocal result
        if not name_var.get().strip():
            name_entry.focus_set()
            return
        capture = {"type": "scene"}
        if with_capture:
            idx = [c["label"] for c in choices].index(capture_var.get())
            capture = choices[idx]["capture"]
        result = {"name": name_var.get(), "capture": capture}
        root.destroy()

    hint = ttk.Label(buttons, foreground="gray")
    hint.grid(row=0, column=1, sticky="e", padx=(0, 12))

    def update_hint():
        hint.configure(text=f"or press {state['hotkey_text'].upper()}" if hotkey else "")
    update_hint()

    def on_settings():
        nonlocal hotkey
        if open_settings is None:
            return
        state["settings_open"] = True
        try:
            changed = open_settings(root)
        finally:
            state["settings_open"] = False
            if hotkey:
                hotkey.pressed.clear()   # a press made while the settings were open does not count
        if not changed:
            root.focus_force()
            return
        # Settings saved: refresh what depends on them.
        state["scene_label"] = changed.get("scene_label", state["scene_label"])
        update_preview()
        refresh()
        new_hotkey = changed.get("hotkey_text", state["hotkey_text"])
        if with_capture and new_hotkey != state["hotkey_text"]:
            if hotkey:
                hotkey.stop()
            hotkey = _start_hotkey(new_hotkey, log)
            state["hotkey_text"] = new_hotkey
            update_hint()
        root.focus_force()

    if open_settings is not None:
        ttk.Button(buttons, text="Settings…", command=on_settings).grid(row=0, column=0, sticky="w")
    ttk.Button(buttons, text="Cancel", command=root.destroy).grid(row=0, column=2, padx=4)
    ttk.Button(buttons, text="Start recording" if with_capture else "Create project",
               command=on_ok).grid(row=0, column=3)
    root.bind("<Return>", on_ok)
    root.bind("<Escape>", lambda _e: root.destroy())
    name_entry.focus_set()
    name_entry.select_range(0, "end")
    # Started from a Stream Deck or a shortcut: bring the window to the front.
    root.after(150, root.focus_force)

    def poll_hotkey():
        if result is not None:
            return
        if hotkey and hotkey.pressed.is_set() and not state["settings_open"]:
            hotkey.pressed.clear()
            on_ok()
            if result is not None:
                return
        root.after(100, poll_hotkey)
    root.after(100, poll_hotkey)

    try:
        root.mainloop()
    finally:
        if hotkey:
            hotkey.stop()               # released so the REC window can register it again
    return result


# -----------------------------------------------------------------------------
# REC window
# -----------------------------------------------------------------------------
def wait_for_stop(object_name: str, hotkey_text: str, stopped_elsewhere, log=None) -> str:
    """Shows the REC window until Stop, the global hotkey, or a stop made in OBS.

    stopped_elsewhere() -> bool is polled every second (True = OBS no longer records).
    Returns "button", "hotkey" or "external".
    """
    hotkey = _start_hotkey(hotkey_text, log)
    hotkey_hint = f"or press {hotkey_text.upper()}" if hotkey else ""

    reason = "button"
    start = time.monotonic()
    last_poll = start

    root = tk.Tk()
    root.title("SoundRef — REC")
    root.attributes("-topmost", True)
    root.resizable(False, False)
    frame = ttk.Frame(root, padding=10)
    frame.grid()
    timer = tk.Label(frame, text="● REC 00:00", fg="#d00000", font=("Segoe UI", 16, "bold"))
    timer.grid(row=0, column=0, columnspan=2, sticky="w")
    ttk.Label(frame, text=object_name).grid(row=1, column=0, columnspan=2, sticky="w")
    if hotkey_hint:
        ttk.Label(frame, text=hotkey_hint, foreground="gray").grid(row=2, column=0, sticky="w")

    def finish(why: str):
        nonlocal reason
        reason = why
        root.destroy()

    ttk.Button(frame, text="■ Stop", command=lambda: finish("button")).grid(
        row=2, column=1, sticky="e", padx=(12, 0))
    root.protocol("WM_DELETE_WINDOW", lambda: finish("button"))

    # Top-right corner of the main screen.
    root.update_idletasks()
    x = root.winfo_screenwidth() - root.winfo_width() - 40
    root.geometry(f"+{x}+40")

    def tick():
        nonlocal last_poll
        now = time.monotonic()
        if hotkey and hotkey.pressed.is_set():
            hotkey.pressed.clear()
            if now - start >= 1.0:      # ignores a double press of the start button
                finish("hotkey")
                return
        if now - last_poll >= 1.0:
            last_poll = now
            try:
                if stopped_elsewhere():
                    finish("external")
                    return
            except Exception:
                pass
        elapsed = int(now - start)
        timer.configure(text=f"● REC {elapsed // 60:02d}:{elapsed % 60:02d}")
        root.after(100, tick)

    root.after(100, tick)
    try:
        root.mainloop()
    finally:
        if hotkey:
            hotkey.stop()
    return reason
