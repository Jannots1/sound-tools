# -*- coding: utf-8 -*-
"""
obs_client.py — minimal obs-websocket v5 client, Python standard library only
=============================================================================
Replaces the obsws-python package so the tool installs without pip.
Implements what SoundRef needs: the WebSocket handshake, authentication,
requests/responses (events are ignored), and reading OBS's own WebSocket
settings so nobody has to copy the password.

Protocol: https://github.com/obsproject/obs-websocket/blob/master/docs/generated/protocol.md
"""

from __future__ import annotations

import base64
import hashlib
import json
import os
import re
import secrets
import socket
import struct
from pathlib import Path
from types import SimpleNamespace

# -----------------------------------------------------------------------------
# OBS's own WebSocket settings
# -----------------------------------------------------------------------------
OBS_CONFIG_DIR = Path(os.environ.get("APPDATA", str(Path.home()))) / "obs-studio"
OBS_WEBSOCKET_JSON = OBS_CONFIG_DIR / "plugin_config" / "obs-websocket" / "config.json"


def read_obs_websocket_settings() -> dict | None:
    """WebSocket settings saved by OBS (28+), or None if not found.

    Returns {"enabled": bool, "port": int, "password": str, "auth": bool, "source": Path}.
    """
    if OBS_WEBSOCKET_JSON.is_file():
        try:
            data = json.loads(OBS_WEBSOCKET_JSON.read_text(encoding="utf-8"))
            return {
                "enabled": bool(data.get("server_enabled", False)),
                "port": int(data.get("server_port", 4455)),
                "password": str(data.get("server_password", "")),
                "auth": bool(data.get("auth_required", True)),
                "source": OBS_WEBSOCKET_JSON,
            }
        except (ValueError, OSError):
            pass
    # Some OBS versions keep them in user.ini / global.ini, section [OBSWebSocket].
    for ini in (OBS_CONFIG_DIR / "user.ini", OBS_CONFIG_DIR / "global.ini"):
        try:
            text = ini.read_text(encoding="utf-8-sig")
        except OSError:
            continue
        m = re.search(r"^\[OBSWebSocket\]\s*$(.*?)(?=^\[|\Z)", text, re.M | re.S)
        if not m:
            continue
        keys = dict(re.findall(r"^(\w+)=(.*)$", m.group(1), re.M))
        if "ServerEnabled" in keys or "ServerPort" in keys:
            return {
                "enabled": keys.get("ServerEnabled", "false").lower() == "true",
                "port": int(keys.get("ServerPort", "4455") or 4455),
                "password": keys.get("ServerPassword", ""),
                "auth": keys.get("AuthRequired", "true").lower() == "true",
                "source": ini,
            }
    return None


def enable_obs_websocket() -> dict:
    """Turns the WebSocket server on in OBS's settings file (OBS must be closed).

    Keeps the existing port and password; creates a password if there is none.
    Returns the new settings. Raises OSError/ValueError if the file cannot be written.
    """
    data = {}
    if OBS_WEBSOCKET_JSON.is_file():
        data = json.loads(OBS_WEBSOCKET_JSON.read_text(encoding="utf-8"))
    data["server_enabled"] = True
    data.setdefault("server_port", 4455)
    data["auth_required"] = True
    if not data.get("server_password"):
        data["server_password"] = secrets.token_urlsafe(12)
    data.setdefault("alerts_enabled", False)
    data["first_load"] = False
    OBS_WEBSOCKET_JSON.parent.mkdir(parents=True, exist_ok=True)
    OBS_WEBSOCKET_JSON.write_text(json.dumps(data, indent=4), encoding="utf-8")
    return read_obs_websocket_settings()


# -----------------------------------------------------------------------------
# WebSocket client
# -----------------------------------------------------------------------------
class OBSError(Exception):
    """Connection, authentication or request error."""


def _snake(name: str) -> str:
    return re.sub(r"(?<!^)(?=[A-Z])", "_", name).lower()


def _ns(data: dict | None) -> SimpleNamespace:
    """Response data with snake_case attribute names (nested values stay as they are)."""
    return SimpleNamespace(**{_snake(k): v for k, v in (data or {}).items()})


class OBSClient:
    """Synchronous obs-websocket v5 client: one request at a time."""

    def __init__(self, host: str = "localhost", port: int = 4455, password: str = "", timeout: float = 5):
        self._sock = socket.create_connection((host, port), timeout=timeout)
        self._sock.settimeout(timeout)
        self._buf = b""
        self._next_id = 0
        try:
            self._handshake(host, port)
            self._identify(password)
        except Exception:
            self._sock.close()
            raise

    # ---------------------------------------------------------------- framing
    def _handshake(self, host, port):
        key = base64.b64encode(os.urandom(16)).decode()
        self._sock.sendall((
            f"GET / HTTP/1.1\r\nHost: {host}:{port}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
            f"Sec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n"
            f"Sec-WebSocket-Protocol: obswebsocket.json\r\n\r\n").encode())
        while b"\r\n\r\n" not in self._buf:
            chunk = self._sock.recv(4096)
            if not chunk:
                raise OBSError("connection closed during the WebSocket handshake")
            self._buf += chunk
        header, self._buf = self._buf.split(b"\r\n\r\n", 1)
        status_line = header.split(b"\r\n", 1)[0]
        if b" 101 " not in status_line:
            raise OBSError("WebSocket handshake refused: " + status_line.decode(errors="replace"))
        expected = base64.b64encode(hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11")
                                                 .encode()).digest()).decode()
        if expected.lower() not in header.decode(errors="replace").lower():
            raise OBSError("invalid WebSocket handshake answer")

    def _recv_exact(self, n: int) -> bytes:
        while len(self._buf) < n:
            chunk = self._sock.recv(65536)
            if not chunk:
                raise OBSError("connection closed by OBS")
            self._buf += chunk
        out, self._buf = self._buf[:n], self._buf[n:]
        return out

    def _send_frame(self, payload: bytes, opcode: int = 0x1):
        header = bytes([0x80 | opcode])
        n = len(payload)
        if n < 126:
            header += bytes([0x80 | n])
        elif n < 65536:
            header += bytes([0x80 | 126]) + struct.pack(">H", n)
        else:
            header += bytes([0x80 | 127]) + struct.pack(">Q", n)
        mask = os.urandom(4)                       # client frames must be masked
        masked = bytes(b ^ mask[i % 4] for i, b in enumerate(payload))
        self._sock.sendall(header + mask + masked)

    def _recv_message(self) -> dict:
        """Next JSON message (reassembles fragments, answers pings)."""
        data = b""
        while True:
            b1, b2 = self._recv_exact(2)
            fin, opcode = b1 & 0x80, b1 & 0x0F
            n = b2 & 0x7F
            if n == 126:
                n = struct.unpack(">H", self._recv_exact(2))[0]
            elif n == 127:
                n = struct.unpack(">Q", self._recv_exact(8))[0]
            mask = self._recv_exact(4) if b2 & 0x80 else None
            payload = self._recv_exact(n)
            if mask:
                payload = bytes(b ^ mask[i % 4] for i, b in enumerate(payload))
            if opcode == 0x8:                      # close
                reason = payload[2:].decode(errors="replace") if len(payload) > 2 else ""
                code = struct.unpack(">H", payload[:2])[0] if len(payload) >= 2 else 0
                raise OBSError(f"OBS closed the connection ({code} {reason})".strip())
            if opcode == 0x9:                      # ping -> pong
                self._send_frame(payload, 0xA)
                continue
            if opcode == 0xA:
                continue
            data += payload
            if fin:
                return json.loads(data.decode("utf-8"))

    # ---------------------------------------------------------------- protocol
    def _identify(self, password: str):
        hello = self._recv_message()
        if hello.get("op") != 0:
            raise OBSError("unexpected first message from OBS")
        identify = {"rpcVersion": 1, "eventSubscriptions": 0}
        auth = hello["d"].get("authentication")
        if auth:
            if not password:
                raise OBSError("OBS asks for a WebSocket password and none is set")
            secret = base64.b64encode(hashlib.sha256((password + auth["salt"]).encode()).digest()).decode()
            identify["authentication"] = base64.b64encode(
                hashlib.sha256((secret + auth["challenge"]).encode()).digest()).decode()
        self._send_frame(json.dumps({"op": 1, "d": identify}).encode())
        try:
            msg = self._recv_message()
        except OBSError as err:
            if "4009" in str(err):
                raise OBSError("wrong OBS WebSocket password") from None
            raise
        if msg.get("op") != 2:
            raise OBSError("OBS did not accept the identification")

    def call(self, request_type: str, data: dict | None = None) -> SimpleNamespace:
        """Sends a request and returns its responseData (snake_case attributes)."""
        self._next_id += 1
        rid = str(self._next_id)
        msg = {"op": 6, "d": {"requestType": request_type, "requestId": rid}}
        if data:
            msg["d"]["requestData"] = data
        self._send_frame(json.dumps(msg).encode())
        while True:
            reply = self._recv_message()
            if reply.get("op") == 7 and reply["d"].get("requestId") == rid:
                status = reply["d"]["requestStatus"]
                if not status.get("result"):
                    raise OBSError(f"{request_type} failed ({status.get('code')}): {status.get('comment', '')}")
                return _ns(reply["d"].get("responseData"))
            # op 5 = events: ignored

    def disconnect(self):
        try:
            self._send_frame(struct.pack(">H", 1000), 0x8)
        except OSError:
            pass
        self._sock.close()

    # ------------------------------------------------- requests used by SoundRef
    def get_version(self):                     return self.call("GetVersion")
    def get_record_status(self):               return self.call("GetRecordStatus")
    def get_scene_list(self):                  return self.call("GetSceneList")
    def get_current_program_scene(self):       return self.call("GetCurrentProgramScene")
    def get_input_list(self):                  return self.call("GetInputList")
    def get_video_settings(self):              return self.call("GetVideoSettings")
    def get_record_directory(self):            return self.call("GetRecordDirectory")
    def start_record(self):                    return self.call("StartRecord")
    def stop_record(self):                     return self.call("StopRecord")

    def set_current_program_scene(self, name):
        return self.call("SetCurrentProgramScene", {"sceneName": name})

    def create_scene(self, name):
        return self.call("CreateScene", {"sceneName": name})

    def create_input(self, scene_name, input_name, kind, settings, enabled):
        return self.call("CreateInput", {"sceneName": scene_name, "inputName": input_name,
                                         "inputKind": kind, "inputSettings": settings,
                                         "sceneItemEnabled": enabled})

    def set_input_settings(self, name, settings, overlay):
        return self.call("SetInputSettings", {"inputName": name, "inputSettings": settings,
                                              "overlay": overlay})

    def get_scene_item_list(self, scene_name):
        return self.call("GetSceneItemList", {"sceneName": scene_name})

    def create_scene_item(self, scene_name, source_name, enabled=True):
        return self.call("CreateSceneItem", {"sceneName": scene_name, "sourceName": source_name,
                                             "sceneItemEnabled": enabled})

    def get_scene_item_id(self, scene_name, source_name):
        return self.call("GetSceneItemId", {"sceneName": scene_name, "sourceName": source_name})

    def set_scene_item_enabled(self, scene_name, item_id, enabled):
        return self.call("SetSceneItemEnabled", {"sceneName": scene_name, "sceneItemId": item_id,
                                                 "sceneItemEnabled": enabled})

    def set_scene_item_transform(self, scene_name, item_id, transform):
        return self.call("SetSceneItemTransform", {"sceneName": scene_name, "sceneItemId": item_id,
                                                   "sceneItemTransform": transform})

    def set_record_directory(self, path):
        return self.call("SetRecordDirectory", {"recordDirectory": path})
