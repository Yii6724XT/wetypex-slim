"""control.sock client guards: request shape, error paths, and size limits.

The control protocol is the one contract where C++ (service_loop) and Python
(ipc.py) must agree field by field, and hotword/sync commands are used rarely
enough that drift can accumulate unnoticed. A scripted fake backend pins the
Python side of the contract without needing the engine host.
"""
import json
import os
import pathlib
import socket
import threading

import pytest

from wetypex_cli import ipc


def _json_line(payload: dict) -> bytes:
    return json.dumps(payload, ensure_ascii=False).encode("utf-8") + b"\n"


class FakeBackend:
    """Minimal control.sock stand-in speaking the newline-delimited JSON line
    protocol used by the real engine host."""

    def __init__(self, state_dir: pathlib.Path, handler):
        self.state_dir = state_dir
        self.requests = []
        self._handler = handler
        self._stop = threading.Event()
        # Mirror ServiceTransport (src/backend/control.hpp): bind through
        # /proc/self/fd so state dirs longer than sockaddr_un's 108 bytes work.
        self._directory = os.open(state_dir, os.O_RDONLY | os.O_DIRECTORY)
        self._server = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self._server.bind(f"/proc/self/fd/{self._directory}/control.sock")
        self._server.listen(4)
        self._server.settimeout(0.2)
        self._thread = threading.Thread(target=self._serve, daemon=True)

    def start(self):
        self._thread.start()
        return self

    def _serve(self):
        while not self._stop.is_set():
            try:
                conn, _ = self._server.accept()
            except socket.timeout:
                continue
            except OSError:
                break
            with conn:
                conn.settimeout(5)
                data = b""
                while b"\n" not in data:
                    try:
                        chunk = conn.recv(65536)
                    except OSError:
                        chunk = b""
                    if not chunk:
                        data = b""
                        break
                    data += chunk
                if not data:
                    continue  # probe-only connection (backend_alive)
                try:
                    request = json.loads(data.split(b"\n", 1)[0])
                except ValueError:
                    request = None
                self.requests.append(request)
                try:
                    response = self._handler(request)
                    if response:
                        conn.sendall(response)
                except OSError:
                    pass  # client hung up early (oversize reply tests)

    def stop(self):
        self._stop.set()
        try:
            self._server.close()
        except OSError:
            pass
        os.close(self._directory)
        self._thread.join(timeout=2)


@pytest.fixture
def fake_backend(tmp_path):
    """Start a fake engine listening on a throwaway state dir; returns
    (backend, state_dir). One canned response by default."""
    made = []

    def create(handler, state_dir=None):
        state = pathlib.Path(state_dir) if state_dir else tmp_path / "state"
        state.mkdir(parents=True, exist_ok=True)
        server = FakeBackend(state, handler).start()
        made.append(server)
        return server, state

    yield create
    for server in made:
        server.stop()


# ---------------------------------------------------------------------------
# Request shape and round trip
# ---------------------------------------------------------------------------

def test_call_control_sends_wellformed_request(fake_backend):
    server, state = fake_backend(
        lambda request: _json_line({"hotwords": [{"id": "w1"}]}))

    response = ipc.call_control("hotword_list", state=state)

    assert response == {"hotwords": [{"id": "w1"}]}
    request = server.requests[0]
    assert request["op"] == "hotword_list"
    assert request["session"] == 1
    assert request["epoch"] == 1
    assert isinstance(request["seq"], int)


def test_hotword_set_carries_payload_fields(fake_backend):
    server, state = fake_backend(
        lambda request: _json_line({"hotwords": list(request.values())}))

    ipc.hotword_set("jj", "鸡架", "w1", state=state)

    request = server.requests[0]
    assert request["op"] == "hotword_set"
    assert request["key"] == "jj"
    assert request["words"] == "鸡架"
    assert request["id"] == "w1"


def test_hotword_delete_clears_key_and_words(fake_backend):
    server, state = fake_backend(lambda request: _json_line({"hotwords": []}))

    ipc.hotword_delete("w1", state=state)

    request = server.requests[0]
    assert request["op"] == "hotword_set"
    assert request["id"] == "w1"
    assert request["key"] == ""
    assert request["words"] == ""


# ---------------------------------------------------------------------------
# Error paths
# ---------------------------------------------------------------------------

def test_backend_error_becomes_runtime_error(fake_backend):
    _, state = fake_backend(lambda request: _json_line({"error": "词库正忙"}))
    with pytest.raises(RuntimeError, match="词库正忙"):
        ipc.call_control("hotword_list", state=state)


def test_invalid_json_response_is_rejected(fake_backend):
    _, state = fake_backend(lambda request: b"not json at all\n")
    with pytest.raises(RuntimeError, match="无效响应"):
        ipc.call_control("hotword_list", state=state)


def test_non_object_json_response_is_rejected(fake_backend):
    _, state = fake_backend(lambda request: b"[1, 2, 3]\n")
    with pytest.raises(RuntimeError, match="无效响应"):
        ipc.call_control("hotword_list", state=state)


def test_closed_channel_is_reported(fake_backend):
    _, state = fake_backend(lambda request: b"")
    with pytest.raises(RuntimeError, match="意外关闭了连接"):
        ipc.call_control("hotword_list", state=state)


def test_oversize_reply_is_rejected(fake_backend):
    # One huge line without a newline: the client must give up past 4 MiB.
    _, state = fake_backend(lambda request: b"x" * (4 * 1024 * 1024 + 1))
    with pytest.raises(RuntimeError, match="超出大小限制"):
        ipc.call_control("hotword_list", state=state)


def test_missing_state_dir_means_backend_not_running(tmp_path):
    with pytest.raises(RuntimeError, match="尚未运行"):
        ipc.call_control("hotword_list", state=tmp_path / "nowhere")


# ---------------------------------------------------------------------------
# backend_alive probe
# ---------------------------------------------------------------------------

def test_backend_alive_requires_control_socket(tmp_path):
    state = tmp_path / "state"
    state.mkdir()
    assert ipc.backend_alive(state=state) is False
    assert ipc.backend_alive(state=tmp_path / "missing") is False


def test_backend_alive_detects_listening_socket(fake_backend):
    _, state = fake_backend(lambda request: _json_line({}))
    assert ipc.backend_alive(state=state) is True


# ---------------------------------------------------------------------------
# group sync contract: ValueError = client-side validation rejected the
# group dict; RuntimeError = anything the backend or transport reported.
# ---------------------------------------------------------------------------

def test_group_sync_rounds_trip_group_state(fake_backend):
    def handler(request):
        return _json_line({
            "requested": True,
            "group_id": request["group_id"],
            "func_switch": request["func_switch"],
            "hotword_version": request["hotword_version"],
        })

    server, state = fake_backend(handler)
    group = {"group_id": 5, "func_switch": 3, "hotword_version": 11}

    ipc.request_group_sync(group, state=state)

    request = server.requests[0]
    assert request["op"] == "group_sync"
    assert request["group_id"] == 5
    assert request["func_switch"] == 3
    assert request["hotword_version"] == 11


def test_group_sync_without_group_sends_zeroed_flags(fake_backend):
    def handler(request):
        return _json_line({
            "requested": True,
            "group_id": request["group_id"],
            "func_switch": request["func_switch"],
            "hotword_version": request["hotword_version"],
        })

    server, state = fake_backend(handler)
    ipc.request_group_sync({}, state=state)
    request = server.requests[0]
    assert request["group_id"] == 0
    assert request["func_switch"] == 0
    assert request["hotword_version"] == 0


def test_group_sync_rejects_version_mismatch(fake_backend):
    _, state = fake_backend(
        lambda request: _json_line({"requested": True, "group_id": 5,
                                    "func_switch": 99, "hotword_version": 11}))
    with pytest.raises(RuntimeError, match="版本不匹配"):
        ipc.request_group_sync(
            {"group_id": 5, "func_switch": 3, "hotword_version": 11},
            state=state)


def test_group_sync_reports_backend_rejection(fake_backend):
    # A rejection carrying an error surfaces as RuntimeError from call_control.
    _, state = fake_backend(
        lambda request: _json_line({"requested": False, "error": "核心忙"}))
    with pytest.raises(RuntimeError, match="核心忙"):
        ipc.request_group_sync(
            {"group_id": 5, "func_switch": 3, "hotword_version": 11},
            state=state)


def test_group_sync_rejection_without_error_details(fake_backend):
    # Drift guard: the current backend never refuses without an error field.
    _, state = fake_backend(lambda request: _json_line({"requested": False}))
    with pytest.raises(RuntimeError, match="未接受同步请求"):
        ipc.request_group_sync(
            {"group_id": 5, "func_switch": 3, "hotword_version": 11},
            state=state)


@pytest.mark.parametrize("group", [
    {"group_id": "not-a-number"},
    {"group_id": -1},
    {"group_id": 2 ** 63},
    {"group_id": 5, "func_switch": "bad"},
])
def test_group_sync_rejects_invalid_group_state(group, tmp_path):
    # Validation happens client side, before any socket traffic.
    with pytest.raises(ValueError, match="设备组同步状态无效"):
        ipc.request_group_sync(group, state=tmp_path / "state")


# ---------------------------------------------------------------------------
# Long state paths (the /proc/self/fd connect trick)
# ---------------------------------------------------------------------------

def test_long_state_path_still_connects(fake_backend, tmp_path):
    deep = tmp_path
    for _ in range(14):
        deep = deep / "state-dir-with-long-name"
    socket_path = str(deep / "control.sock")
    assert len(socket_path) > 108  # beyond AF_UNIX sun_path capacity

    _, state = fake_backend(
        lambda request: _json_line({"hotwords": [{"id": "w1"}]}),
        state_dir=deep,
    )
    assert ipc.call_control("hotword_list", state=state)["hotwords"][0]["id"] == "w1"
