"""Cross-device clipboard and device-group synchronization daemon."""
import fcntl
import hashlib
import os
import sys
import time

from . import account, clipboard_cos, clipboard_io, ipc, paths


def _safe_group_info(cursor: int) -> dict:
    try:
        return account.group_info(cursor)
    except (OSError, RuntimeError, ValueError):
        return {"ok": False}


def _safe_send_clipboard(group_id: int, text: str) -> dict:
    try:
        return account.send_clipboard(group_id, text)
    except (OSError, RuntimeError, ValueError):
        return {"ok": False}


def _safe_send_image(group_id: int, image_bytes: bytes) -> dict:
    try:
        return account.send_image(group_id, image_bytes)
    except (OSError, RuntimeError, ValueError):
        return {"ok": False}


def main(argv: list[str] | None = None) -> None:
    args = sys.argv[1:] if argv is None else argv
    once = "--once" in args

    state = paths.state_dir()
    state.mkdir(parents=True, exist_ok=True)
    state.chmod(0o700)
    lock_path = state / "syncd.lock"
    lock_file = lock_path.open("a+")
    lock_path.chmod(0o600)
    try:
        fcntl.flock(lock_file, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError:
        return

    runtime_path = state / "sync-runtime.json"
    runtime_state = paths.read_json(runtime_path, {})
    if not isinstance(runtime_state, dict):
        runtime_state = {}

    last_group_id = int(runtime_state.get("group_id", 0))
    last_remote_version = int(runtime_state.get("remote_version", 0))
    last_local_kind = str(runtime_state.get("local_kind", ""))
    last_local_digest = str(runtime_state.get("local_digest", ""))
    last_clipboard_enabled = bool(runtime_state.get("clipboard_enabled", False))
    baseline_pending = bool(
        runtime_state.get("clipboard_baseline_pending", not last_clipboard_enabled)
    )

    for obsolete in (state / "clipboard-inbox.json", state / "clipboard-outbox.json"):
        obsolete.unlink(missing_ok=True)

    try:
        while True:
            helper_env = os.environ.copy()
            helper_env["QT_IM_MODULE"] = "none"
            group = _safe_group_info(last_remote_version)
            if group.get("ok"):
                paths.write_json_atomic(
                    state / "sync-state.json",
                    {k: v for k, v in group.items() if k not in ("clipboard", "clipboard_binary")},
                )
                core_sync_requested = False
                core_sync_error = ""
                try:
                    ipc.request_group_sync(group, state=state, timeout=0.5)
                    core_sync_requested = True
                except (OSError, RuntimeError, ValueError) as error:
                    core_sync_error = str(error)

                group_id = int(group.get("group_id", 0))
                functions = int(group.get("func_switch", 0))
                clipboard_enabled = bool(group_id and (functions & 1))
                same_group = group_id == last_group_id
                was_clipboard_enabled = last_clipboard_enabled and same_group

                if group_id != last_group_id:
                    last_group_id = group_id
                    last_remote_version = 0
                    baseline_pending = True
                if not clipboard_enabled or not was_clipboard_enabled:
                    baseline_pending = True

                local = None
                local_kind = ""
                local_digest = ""
                if clipboard_enabled:
                    local = clipboard_io.local_clipboard(helper_env)
                    local_kind = local[0] if local else ""
                    local_digest = local[2] if local else ""
                    if baseline_pending and local is not None:
                        last_local_kind = local_kind
                        last_local_digest = local_digest
                        baseline_pending = False

                if clipboard_enabled and local is not None and not baseline_pending:
                    version = int(group.get("clipboard_version", 0))
                    remote = str(group.get("clipboard", ""))
                    remote_type = int(group.get("clipboard_type", 0))
                    remote_binary = str(group.get("clipboard_binary", ""))
                    from_uin = int(group.get("clipboard_from_uin", 0))
                    self_uin = int(group.get("self_uin", 0))
                    expire_at = int(group.get("clipboard_expire_at", 0))
                    if 0 < expire_at < 100000000000:
                        expire_at *= 1000
                    expired = bool(expire_at and expire_at <= int(time.time() * 1000))

                    local_changed = (
                        not last_local_digest
                        or local_kind != last_local_kind
                        or local_digest != last_local_digest
                    )
                    if local_changed:
                        if local_kind == "empty":
                            last_local_kind = local_kind
                            last_local_digest = local_digest
                            sent = {}
                        elif local_kind == "image":
                            sent = clipboard_cos.upload_image_cos(
                                group_id,
                                local[1],
                                lambda: clipboard_io.clipboard_matches(local, helper_env),
                            )
                            if sent is None:
                                sent = {}
                                if clipboard_io.clipboard_matches(local, helper_env):
                                    sent = _safe_send_image(group_id, local[1])
                        else:
                            sent = _safe_send_clipboard(group_id, local[1].decode("utf-8"))
                        if sent.get("ok"):
                            last_remote_version = max(
                                last_remote_version, int(sent.get("version", 0))
                            )
                            last_local_kind = local_kind
                            last_local_digest = local_digest
                    elif version > last_remote_version and expired:
                        last_remote_version = version
                    elif (version > last_remote_version and from_uin and self_uin and
                          from_uin == self_uin):
                        last_remote_version = version
                    elif (version > last_remote_version and
                          remote_type in (5, 6, 100) and remote_binary):
                        image, permanent_skip = clipboard_cos.decode_remote_image(
                            remote_type, remote_binary
                        )
                        if image:
                            image, norm_skip = clipboard_io.normalize_image(image, helper_env)
                            if norm_skip:
                                last_remote_version = version
                        elif permanent_skip:
                            last_remote_version = version
                        if image and clipboard_io.set_remote_clipboard(
                            "image", image, helper_env, local
                        ):
                            last_local_kind = "image"
                            last_local_digest = hashlib.sha256(image).hexdigest()
                            last_remote_version = version
                    elif version > last_remote_version and remote:
                        encoded = remote.encode("utf-8")
                        if len(encoded) <= 16384 and clipboard_io.set_remote_clipboard(
                            "text", encoded, helper_env, local
                        ):
                            last_local_kind = "text"
                            last_local_digest = hashlib.sha256(encoded).hexdigest()
                            last_remote_version = version
                    elif version > last_remote_version:
                        last_remote_version = version

                paths.write_json_atomic(runtime_path, {
                    "group_id": last_group_id,
                    "core_sync_requested": core_sync_requested,
                    "core_sync_error": core_sync_error,
                    "remote_version": last_remote_version,
                    "local_kind": last_local_kind,
                    "local_digest": last_local_digest,
                    "clipboard_enabled": clipboard_enabled,
                    "clipboard_baseline_pending": baseline_pending,
                })
                last_clipboard_enabled = clipboard_enabled

            if once:
                break
            time.sleep(3 if group.get("ok") else 10)
    finally:
        clipboard_io.stop_clipboard_owner()
        lock_file.close()
