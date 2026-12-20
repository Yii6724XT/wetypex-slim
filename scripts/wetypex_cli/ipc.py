"""Unix socket IPC client for the running WeTypeX input backend (control.sock)."""
import json
import os
import socket
import time

from . import paths


def call_control(op: str, payload: dict | None = None, *, state=None, timeout: float = 15.0) -> dict:
    target_state = state if state is not None else paths.state_dir()
    request = {
        "session": 1,
        "seq": time.time_ns(),
        "epoch": 1,
        "op": op,
        **(payload or {}),
    }
    try:
        directory = os.open(target_state, os.O_RDONLY | os.O_DIRECTORY)
    except OSError as error:
        raise RuntimeError("输入法后端尚未运行，请先启用 WeTypeX 输入法") from error

    try:
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as client:
            client.settimeout(timeout)
            # State paths can exceed AF_UNIX's 108-byte sun_path limit.
            client.connect(f"/proc/self/fd/{directory}/control.sock")
            client.sendall(json.dumps(request, ensure_ascii=False).encode("utf-8") + b"\n")
            reply = bytearray()
            while b"\n" not in reply:
                chunk = client.recv(65536)
                if not chunk:
                    raise RuntimeError("输入核心意外关闭了连接")
                if len(reply) + len(chunk) > 4 * 1024 * 1024:
                    raise RuntimeError("输入核心响应超出大小限制")
                reply.extend(chunk)
    except OSError as error:
        raise RuntimeError("无法连接输入核心，请先启用 WeTypeX 输入法并确保后端运行") from error
    finally:
        os.close(directory)

    try:
        response = json.loads(reply.split(b"\n", 1)[0])
    except ValueError as error:
        raise RuntimeError("输入核心返回了无效响应") from error
    if not isinstance(response, dict):
        raise RuntimeError("输入核心返回了无效响应")
    if response.get("error"):
        raise RuntimeError(str(response["error"]))
    return response


def backend_alive(*, state=None) -> bool:
    target_state = state if state is not None else paths.state_dir()
    sock_path = target_state / "control.sock"
    if not sock_path.exists():
        return False
    try:
        directory = os.open(target_state, os.O_RDONLY | os.O_DIRECTORY)
    except OSError:
        return False
    try:
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as client:
            client.settimeout(0.5)
            client.connect(f"/proc/self/fd/{directory}/control.sock")
        return True
    except OSError:
        return False
    finally:
        os.close(directory)


def hotword_list(*, state=None) -> list[dict]:
    return list(call_control("hotword_list", state=state).get("hotwords", []))


def hotword_set(key: str, words: str, word_id: str = "", *, state=None) -> list[dict]:
    payload = {"key": key, "words": words}
    if word_id:
        payload["id"] = word_id
    return list(call_control("hotword_set", payload, state=state).get("hotwords", []))


def hotword_delete(word_id: str, *, state=None) -> list[dict]:
    return list(
        call_control("hotword_set", {"id": word_id, "key": "", "words": ""}, state=state)
        .get("hotwords", [])
    )


def request_group_sync(group: dict, *, state=None, timeout: float = 10.0) -> dict:
    def _num(name: str) -> int:
        try:
            value = int(group.get(name, 0))
        except (TypeError, ValueError) as error:
            raise ValueError("设备组同步状态无效") from error
        if not 0 <= value < 2**63:
            raise ValueError("设备组同步状态无效")
        return value

    group_id = _num("group_id")
    payload = {
        "group_id": group_id,
        "func_switch": _num("func_switch") if group_id else 0,
        "hotword_version": _num("hotword_version") if group_id else 0,
    }
    # call_control turns any reply carrying "error" into RuntimeError, so a
    # response returned here means the core reported no failure. The checks
    # below only guard against protocol drift from a mismatched core build.
    response = call_control("group_sync", payload, state=state, timeout=timeout)
    if not response.get("requested"):
        raise RuntimeError("输入核心未接受同步请求")
    if any(response.get(name) != payload[name]
           for name in ("group_id", "func_switch", "hotword_version")):
        raise RuntimeError("同步组件版本不匹配，请重启输入法后重试")
    return response
