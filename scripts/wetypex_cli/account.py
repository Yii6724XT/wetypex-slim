"""Account pairing, device group management, clipboard upload, and network diagnostics."""
import fcntl
import json
import os
import pathlib
import subprocess
import time

from . import ipc, paths

STATUS_NAMES = {0: "waiting", 1: "success", 2: "cancelled", 3: "timeout"}
STATUS_LABELS = {0: "等待手机确认", 1: "配对成功", 2: "已取消", 3: "已超时"}
MAX_IMAGE_BYTES = 8 * 1024 * 1024
MAX_COS_JSON_BYTES = 16384


def _ensure_runtime_ready() -> tuple[pathlib.Path, pathlib.Path]:
    runtime = paths.runtime_dir()
    support = paths.support_dir()
    if not (runtime / "manifest.txt").is_file():
        raise RuntimeError("尚未准备原版运行时，请先运行: wetypex runtime install --download --accept-upstream-license")
    return runtime, support


def network_info() -> dict:
    support = paths.support_dir()
    host = support / "wetypex-engine-host"
    if not host.is_file():
        raise RuntimeError(f"缺少宿主组件: {host}")
    try:
        proc = subprocess.run(
            [str(host), str(support), "network-info"],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            timeout=10,
        )
    except (OSError, subprocess.TimeoutExpired) as error:
        raise RuntimeError(f"执行网络桥自检失败: {error}") from error
    if proc.returncode != 0:
        detail = proc.stderr.decode("utf-8", "replace").strip()
        raise RuntimeError(detail or "network-info 检查失败")
    return json.loads(proc.stdout.decode("utf-8", "replace"))


def _run_business_op(
    operation_env_name: str,
    operation_value: str,
    *,
    group_id: int = 0,
    stage_file: tuple[str, bytes] | None = None,
    retry_if_invalid_match_code: bool = False,
) -> dict:
    runtime, support = _ensure_runtime_ready()
    account = paths.account_dir()
    business = account / "business"
    business.mkdir(parents=True, exist_ok=True)
    account.chmod(0o700)
    business.chmod(0o700)

    lock_path = account / "account.lock"
    log_path = account / "last-network.log"
    staged_path: pathlib.Path | None = None

    with lock_path.open("a+") as lock_file:
        lock_path.chmod(0o600)
        deadline = time.monotonic() + 20.0
        while True:
            try:
                fcntl.flock(lock_file, fcntl.LOCK_EX | fcntl.LOCK_NB)
                break
            except BlockingIOError:
                if time.monotonic() >= deadline:
                    raise RuntimeError("账户数据库正被其他操作占用，请稍后重试")
                time.sleep(0.1)

        try:
            if stage_file is not None:
                filename, payload = stage_file
                staged_path = business / filename
                staged_path.write_bytes(payload)
                staged_path.chmod(0o600)

            extra_env = {
                "WETYPE_DEVICE_MODEL": paths.device_model(),
                "WETYPE_WORK_DIR": "/work/business",
                "WETYPE_IDENTITY_FILE": "/work/identity.json",
                "WETYPE_NETWORK_LIVE": "1",
                "WETYPE_GROUP_ID": str(group_id),
                operation_env_name: operation_value,
            }
            cmd = paths.bwrap_cmd(
                runtime,
                support,
                account,
                network=True,
                extra_env=extra_env,
                host_args=["/input", "business-service"],
            )

            def _exec_once() -> dict:
                with log_path.open("wb") as log_file:
                    proc = subprocess.run(
                        cmd,
                        env={"PATH": os.environ.get("PATH", "/usr/bin:/bin")},
                        stdout=subprocess.PIPE,
                        stderr=log_file,
                        timeout=40,
                    )
                if log_path.exists():
                    log_path.chmod(0o600)
                if proc.returncode != 0:
                    raise RuntimeError(f"无法初始化原版账户服务，请查看日志: {log_path}")
                try:
                    return json.loads(proc.stdout.decode("utf-8", "replace"))
                except ValueError as error:
                    raise RuntimeError(f"账户服务返回了无效数据，请查看日志: {log_path}") from error

            data = _exec_once()
            if retry_if_invalid_match_code:
                code = str(data.get("match_code", ""))
                if data.get("pairing_error") != 0 or len(code) != 6:
                    # A newly issued UIN requires the original network context to restart once.
                    data = _exec_once()

            identity_path = account / "identity.json"
            if identity_path.exists():
                identity_path.chmod(0o600)
            return data
        except subprocess.TimeoutExpired as error:
            raise RuntimeError(f"原版账户服务请求超时，请查看日志: {log_path}") from error
        finally:
            if staged_path is not None:
                staged_path.unlink(missing_ok=True)


def pairing_code() -> dict:
    data = _run_business_op("WETYPE_PAIRING_CODE", "1", retry_if_invalid_match_code=True)
    transport_error = int(data.get("pairing_error", -1))
    code = str(data.get("match_code", ""))
    ok = transport_error == 0 and len(code) == 6
    return {
        "ok": ok,
        "match_code": code if transport_error == 0 else "",
        "error": transport_error,
    }


def pairing_status(code: str) -> dict:
    if not (len(code) == 6 and code.isdecimal()):
        raise ValueError("匹配码必须是 6 位数字")
    data = _run_business_op("WETYPE_PAIRING_STATUS_CODE", code)
    transport_error = int(data.get("pairing_error", -1))
    status = int(data.get("status", -1))
    return {
        "ok": transport_error == 0 and status in STATUS_NAMES,
        "status": status,
        "status_name": STATUS_NAMES.get(status, "unknown"),
        "bind_id": str(data.get("bind_id", "")),
        "show_reconfirm": bool(data.get("show_reconfirm", False)),
        "error": transport_error,
    }


def confirm_bind(bind_id: str) -> dict:
    if not bind_id:
        raise ValueError("bind_id 不能为空")
    data = _run_business_op("WETYPE_CONFIRM_BIND_ID", bind_id)
    transport_error = int(data.get("pairing_error", -1))
    service_error = int(data.get("response_error_code", -1))
    return {
        "ok": transport_error == 0 and service_error == 0,
        "group_id": int(data.get("group_id", 0)),
        "error": transport_error,
        "service_error": service_error,
    }


def group_info(clipboard_version: int = 0) -> dict:
    if clipboard_version < 0:
        raise ValueError("clipboard_version 不能为负数")
    data = _run_business_op("WETYPE_GROUP_INFO", str(clipboard_version))
    transport_error = int(data.get("pairing_error", -1))
    service_error = int(data.get("response_error_code", -1))
    return {
        "ok": transport_error == 0 and service_error == 0,
        "group_id": int(data.get("group_id", 0)),
        "self_uin": int(data.get("uin", 0)),
        "func_switch": int(data.get("func_switch", 0)),
        "devices": data.get("devices", []),
        "clipboard": str(data.get("clipboard", "")),
        "clipboard_version": int(data.get("clipboard_version", 0)),
        "clipboard_type": int(data.get("clipboard_type", 0)),
        "clipboard_binary": str(data.get("clipboard_binary", "")),
        "clipboard_expire_at": int(data.get("clipboard_expire_at", 0)),
        "clipboard_expiration": int(data.get("clipboard_expiration", 0)),
        "clipboard_from_uin": int(data.get("clipboard_from_uin", 0)),
        "hotword_version": int(data.get("hotword_version", 0)),
        "error": transport_error,
        "service_error": service_error,
    }


def set_functions(group_id: int, mask: int) -> dict:
    if not (0 < group_id < 2**64 and 0 <= mask < 2**64):
        raise ValueError("GROUP_ID 或功能掩码超出 64 位无符号整数范围")
    data = _run_business_op("WETYPE_SET_FUNCTIONS", str(mask), group_id=group_id)
    transport_error = int(data.get("pairing_error", -1))
    service_error = int(data.get("response_error_code", -1))
    return {
        "ok": transport_error == 0 and service_error == 0,
        "group_id": group_id,
        "func_switch": mask,
        "error": transport_error,
        "service_error": service_error,
    }


def send_clipboard(group_id: int, text: str) -> dict:
    if group_id <= 0:
        raise ValueError("GROUP_ID 必须为正整数")
    if not text:
        raise ValueError("发送内容不能为空")
    if len(text) > 16384:
        raise ValueError("剪贴板文本超过 16384 字符限制")
    data = _run_business_op("WETYPE_SEND_CLIPBOARD", text, group_id=group_id)
    transport_error = int(data.get("pairing_error", -1))
    service_error = int(data.get("response_error_code", -1))
    return {
        "ok": transport_error == 0 and service_error == 0,
        "version": int(data.get("clipboard_version", 0)),
        "error": transport_error,
        "service_error": service_error,
    }


def send_image(group_id: int, image_bytes: bytes) -> dict:
    if not (0 < len(image_bytes) <= MAX_IMAGE_BYTES):
        raise ValueError(f"图片大小必须在 1..{MAX_IMAGE_BYTES} 字节之间")
    data = _run_business_op(
        "WETYPE_SEND_CLIPBOARD_IMAGE",
        "/work/business/clipboard-upload.bin",
        group_id=group_id,
        stage_file=("clipboard-upload.bin", image_bytes),
    )
    transport_error = int(data.get("pairing_error", -1))
    service_error = int(data.get("response_error_code", -1))
    return {
        "ok": transport_error == 0 and service_error == 0,
        "version": int(data.get("clipboard_version", 0)),
        "error": transport_error,
        "service_error": service_error,
    }


def send_image_cos(group_id: int, descriptor_bytes: bytes) -> dict:
    if not (0 < len(descriptor_bytes) <= MAX_COS_JSON_BYTES):
        raise ValueError(f"COS 描述 JSON 大小必须在 1..{MAX_COS_JSON_BYTES} 字节之间")
    data = _run_business_op(
        "WETYPE_SEND_CLIPBOARD_IMAGE_COS",
        "/work/business/clipboard-upload.json",
        group_id=group_id,
        stage_file=("clipboard-upload.json", descriptor_bytes),
    )
    transport_error = int(data.get("pairing_error", -1))
    service_error = int(data.get("response_error_code", -1))
    return {
        "ok": transport_error == 0 and service_error == 0,
        "version": int(data.get("clipboard_version", 0)),
        "error": transport_error,
        "service_error": service_error,
    }


def apply_cos_token(param_json: str | None = None) -> dict:
    value = param_json or '{"log_fully_custom_path": "mac_clipboard.png"}'
    try:
        parsed = json.loads(value)
        valid = len(value.encode("utf-8")) <= 1024 and isinstance(parsed, dict)
    except (ValueError, RecursionError):
        valid = False
    if not valid:
        raise ValueError("apply-cos-token 需要不超过 1024 字节的 JSON 对象")
    data = _run_business_op("WETYPE_APPLY_COS_TOKEN", value)
    transport_error = int(data.get("pairing_error", -1))
    service_error = int(data.get("response_error_code", -1))
    upload_url = str(data.get("cos_upload_url", ""))
    download_url = str(data.get("cos_download_url", ""))
    ok = transport_error == 0 and service_error == 0 and bool(upload_url) and bool(download_url)
    return {
        "ok": ok,
        "upload_url": upload_url,
        "download_url": download_url,
        "file_size_limit_in_kb": int(data.get("cos_file_size_limit_in_kb", 0)),
        "error": transport_error,
        "service_error": service_error,
    }


def unbind(uin: int) -> dict:
    if uin <= 0:
        raise ValueError("设备 UIN 必须为正整数")
    data = _run_business_op("WETYPE_UNBIND_UIN", str(uin))
    transport_error = int(data.get("pairing_error", -1))
    service_error = int(data.get("response_error_code", -1))
    return {
        "ok": transport_error == 0 and service_error == 0,
        "error": transport_error,
        "service_error": service_error,
    }


def resolve_group_id(explicit: int | None = None) -> int:
    if explicit and explicit > 0:
        return explicit
    cached = paths.read_json(paths.state_dir() / "sync-state.json", {})
    if isinstance(cached, dict):
        gid = int(cached.get("group_id", 0) or 0)
        if gid > 0:
            return gid
    info = group_info(0)
    if not info.get("ok"):
        raise RuntimeError("无法获取设备组，请检查网络与配对状态")
    gid = int(info.get("group_id", 0))
    if gid <= 0:
        raise RuntimeError("尚未关联设备，请先运行: wetypex account pair")
    return gid


def sync_now(refresh_state: bool = False) -> dict:
    config = paths.read_json(paths.config_path(), {})
    if isinstance(config, dict) and config.get("standalone", False):
        raise ValueError("单机模式已开启，请关闭后再请求同步")
    state = paths.state_dir()
    runtime_state = paths.read_json(state / "sync-runtime.json", {})
    cursor = 0
    if isinstance(runtime_state, dict):
        try:
            cursor = max(0, int(runtime_state.get("remote_version", 0)))
        except (TypeError, ValueError):
            cursor = 0
    group = group_info(cursor)
    if not group.get("ok"):
        raise RuntimeError("无法获取设备组，请检查网络与配对状态")
    group_id = int(group.get("group_id", 0))
    functions = int(group.get("func_switch", 0))
    if not group_id:
        raise ValueError("尚未关联设备，请先完成设备配对")
    if not (functions & 6) and not refresh_state:
        raise ValueError("个人词库和常用语同步均未开启，请先通过 wetypex account features 开启")
    ipc.request_group_sync(group, state=state)
    return {
        "ok": True,
        "requested": True,
        "group_id": group_id,
        "dictionary_enabled": bool(functions & 4),
        "phrases_enabled": bool(functions & 2),
    }
