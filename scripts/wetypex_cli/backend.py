"""Launch the sandboxed WeTypeX engine host via execvpe (no resident Python)."""
import fcntl
import os
import sys
import time

from . import paths


def _acquire_backend_lock(state_dir) -> int:
    lock_path = state_dir / "backend.lock"
    fd = os.open(lock_path, os.O_WRONLY | os.O_CREAT, 0o600)
    deadline = time.monotonic() + 5.0
    while True:
        try:
            fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
            # Keep the lock fd open across exec so bwrap holds it for the backend lifetime.
            os.set_inheritable(fd, True)
            return fd
        except BlockingIOError:
            if time.monotonic() >= deadline:
                os.close(fd)
                sys.stderr.write("另一个 WeTypeX 后端实例正在运行。\n")
                raise SystemExit(73)
            time.sleep(0.1)


def main() -> None:
    os.umask(0o077)
    runtime = paths.runtime_dir()
    state = paths.state_dir()
    account = paths.account_dir()
    support = paths.support_dir()

    if not (runtime / "manifest.txt").is_file():
        sys.stderr.write("尚未准备原版运行时，请先运行: wetypex runtime install --download --accept-upstream-license\n")
        raise SystemExit(78)

    (state / "user").mkdir(parents=True, exist_ok=True)
    state.chmod(0o700)
    _acquire_backend_lock(state)

    cleanup = state / "user/persistent_data/user_dict_clean_up.bin"
    cleanup.unlink(missing_ok=True)

    if os.environ.get("WETYPE_DEBUG") != "1":
        devnull = os.open(os.devnull, os.O_WRONLY)
        os.dup2(devnull, 2)
        os.close(devnull)

    config = paths.read_json(paths.config_path(), {})
    standalone = bool(config.get("standalone", False)) if isinstance(config, dict) else False

    extra_env = {"TZ": os.environ.get("TZ") or "/etc/localtime"}
    network = False

    if not standalone:
        identity = paths.read_json(account / "identity.json", {})
        if isinstance(identity, dict):
            uin = str(identity.get("uin", "") or "")
            device_code = str(identity.get("device_code", "") or "")
            if uin and device_code:
                sync_state = paths.read_json(state / "sync-state.json", {})
                if not isinstance(sync_state, dict):
                    sync_state = {}
                network = True
                extra_env.update({
                    "WETYPE_NETWORK_LIVE": "1",
                    "WETYPE_CORE_UIN": uin,
                    "WETYPE_CORE_DEVICE_CODE": device_code,
                    "WETYPE_DEVICE_MODEL": paths.device_model(),
                    "WETYPE_GROUP_ID": str(int(sync_state.get("group_id", 0) or 0)),
                    "WETYPE_GROUP_FUNCTIONS": str(int(sync_state.get("func_switch", 0) or 0)),
                    "WETYPE_HOTWORD_VERSION": str(int(sync_state.get("hotword_version", 0) or 0)),
                })

    cmd = paths.bwrap_cmd(
        runtime,
        support,
        state,
        network=network,
        extra_env=extra_env,
        host_args=["/input", "serve"],
    )
    os.execvpe(cmd[0], cmd, {"PATH": os.environ.get("PATH", "/usr/bin:/bin")})
