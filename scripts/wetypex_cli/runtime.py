"""Prepare and validate the official macOS x86_64 WeType runtime."""
import hashlib
import json
import os
import pathlib
import select
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.parse
import urllib.request
import zipfile

from . import account, paths

ALLOWED_HOSTS = {"download.weread.qq.com", "dldir1.qq.com", "dldir1v6.qq.com"}
REQUIRED_RUNTIME_FILES = (
    "image.macho",
    "manifest.txt",
    "symbols.txt",
    "dicts.txt",
    "runtime.json",
)


def load_profile() -> dict:
    profile_path = paths.data_dir() / "runtime-profiles.json"
    return json.loads(profile_path.read_text(encoding="utf-8"))


def _sha256_file(path: pathlib.Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def _verify_url(url: str, *, allow_cdn: bool = False) -> None:
    parsed = urllib.parse.urlsplit(url)
    host = parsed.hostname or ""
    if parsed.scheme == "https" and host in ALLOWED_HOSTS:
        return
    if (allow_cdn and parsed.scheme == "https" and
            host.endswith(".cdntips.net") and
            any(parsed.path.startswith(f"/{allowed}/") for allowed in ALLOWED_HOSTS)):
        return
    raise ValueError(f"不允许的下载域名: {url}")


def _download_archive(url: str, expected_sha256: str, destination: pathlib.Path, progress_cb=None) -> None:
    _verify_url(url)
    if progress_cb:
        progress_cb(f"正在下载官方安装包: {url}")
    request = urllib.request.Request(url, headers={"User-Agent": "WeTypeX-Setup/1.0"})

    class OfficialRedirect(urllib.request.HTTPRedirectHandler):
        def redirect_request(self, req, fp, code, msg, headers, newurl):
            _verify_url(newurl, allow_cdn=True)
            return super().redirect_request(req, fp, code, msg, headers, newurl)

    opener = urllib.request.build_opener(OfficialRedirect())
    partial = destination.with_suffix(destination.suffix + ".part")
    digest = hashlib.sha256()
    downloaded = 0
    next_report = 32 * 1024 * 1024
    with opener.open(request, timeout=120) as response, partial.open("wb") as out:
        _verify_url(response.geturl(), allow_cdn=True)
        while True:
            chunk = response.read(1024 * 1024)
            if not chunk:
                break
            out.write(chunk)
            digest.update(chunk)
            downloaded += len(chunk)
            if progress_cb and downloaded >= next_report:
                progress_cb(f"已下载: {downloaded // (1024 * 1024)} MiB")
                next_report += 32 * 1024 * 1024
    actual = digest.hexdigest()
    if actual != expected_sha256:
        partial.unlink(missing_ok=True)
        raise ValueError(f"安装包 SHA-256 校验失败: 期望 {expected_sha256}，实际 {actual}")
    partial.replace(destination)


def _prepare_from_archive(archive_path: pathlib.Path, target: pathlib.Path, profile: dict) -> None:
    actual = _sha256_file(archive_path)
    if actual != profile["sha256"]:
        raise ValueError(f"安装包 SHA-256 校验失败: 期望 {profile['sha256']}，实际 {actual}")

    helper = paths.data_dir() / "prepare_macos_runtime.py"
    if not helper.is_file():
        raise FileNotFoundError(f"缺少运行时解包工具: {helper}")

    target.parent.mkdir(parents=True, exist_ok=True)
    staging = pathlib.Path(tempfile.mkdtemp(prefix=".runtime-prepare-", dir=target.parent))
    try:
        resources = staging / "resources"
        resources.mkdir(parents=True, exist_ok=True)
        engine_spec = profile["engine"]
        with zipfile.ZipFile(archive_path) as archive:
            raw_binary = archive.read(engine_spec["member"])
            if hashlib.sha256(raw_binary).hexdigest() != engine_spec["sha256"]:
                raise ValueError("原版核心二进制 SHA-256 校验失败")
            (staging / "raw-engine").write_bytes(raw_binary)
            subprocess.run(
                [
                    sys.executable,
                    str(helper),
                    str(staging / "raw-engine"),
                    str(staging),
                    "--expected-sha256", engine_spec["sha256"],
                    "--architecture", "x86_64",
                ],
                check=True,
            )
            (staging / "raw-engine").unlink(missing_ok=True)
            if _sha256_file(staging / "image.macho") != engine_spec["slice_sha256"]:
                raise ValueError("x86_64 Mach-O 切片 SHA-256 校验失败")

            dict_prefix = "WeType.app/Contents/Resources/imeData.bundle/"
            for name, meta in sorted(profile["dictionaries"].items()):
                payload = archive.read(dict_prefix + name)
                if len(payload) != meta["size"] or hashlib.sha256(payload).hexdigest() != meta["sha256"]:
                    raise ValueError(f"词典校验失败: {name}")
                (resources / name).write_bytes(payload)
            rows = json.loads((resources / "index.json").read_text(encoding="utf-8"))
            dict_lines = [
                f"{row['type']} {row['version']} {row['name']}"
                for row in rows
                if not row.get("is_cell") and (resources / row["name"]).is_file()
            ]
            if not dict_lines:
                raise ValueError("index.json 中未找到有效词典项")
            (staging / "dicts.txt").write_text("\n".join(dict_lines) + "\n", encoding="utf-8")

        (staging / "runtime.json").write_text(
            json.dumps({"version": profile["version"], "architecture": "x86_64"}, indent=2) + "\n",
            encoding="utf-8",
        )
        backup = None
        if target.is_symlink() or target.exists():
            backup = target.with_name(".runtime-old")
            if backup.is_symlink() or backup.exists():
                shutil.rmtree(backup) if backup.is_dir() and not backup.is_symlink() else backup.unlink()
            os.rename(target, backup)
        os.rename(staging, target)
        if backup is not None:
            shutil.rmtree(backup) if backup.is_dir() and not backup.is_symlink() else backup.unlink()
    except BaseException:
        if staging.exists():
            shutil.rmtree(staging, ignore_errors=True)
        raise


def inspect_runtime() -> dict:
    profile = load_profile()
    target = paths.runtime_dir()
    missing = [name for name in REQUIRED_RUNTIME_FILES if not (target / name).is_file()]
    if not (target / "resources").is_dir():
        missing.append("resources/")
    else:
        for name in profile["dictionaries"]:
            if not (target / "resources" / name).is_file():
                missing.append(f"resources/{name}")
    meta = paths.read_json(target / "runtime.json", {})
    version = str(meta.get("version", "")) if isinstance(meta, dict) else ""
    return {
        "runtime": str(target),
        "architecture": "x86_64",
        "supported_runtime_version": profile["version"],
        "runtime_version": version,
        "runtime_installed": not missing,
        "missing_runtime": missing,
    }


def install_from_archive(archive_path: pathlib.Path) -> dict:
    profile = load_profile()
    _prepare_from_archive(archive_path, paths.runtime_dir(), profile)
    return inspect_runtime()


def install_from_download(progress_cb=None) -> dict:
    profile = load_profile()
    target = paths.runtime_dir()
    with tempfile.TemporaryDirectory(prefix=".wetypex-dl-") as tmp:
        archive = pathlib.Path(tmp) / "WeType.zip"
        _download_archive(profile["url"], profile["sha256"], archive, progress_cb=progress_cb)
        _prepare_from_archive(archive, target, profile)
    return inspect_runtime()


def _probe_core(command: list[str], timeout: int = 25) -> tuple[bool, str]:
    with tempfile.TemporaryFile() as errors:
        process = subprocess.Popen(
            command,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=errors,
            env={},
        )
        pending = b""
        deadline = time.monotonic() + timeout
        sequence = 0

        def receive() -> dict:
            nonlocal pending
            while b"\n" not in pending:
                remaining = deadline - time.monotonic()
                if remaining <= 0 or not select.select([process.stdout], [], [], remaining)[0]:
                    raise RuntimeError("原版输入核心响应超时")
                block = os.read(process.stdout.fileno(), 65536)
                if not block:
                    raise RuntimeError("原版输入核心意外关闭了通道")
                pending += block
                if len(pending) > 4 * 1024 * 1024:
                    raise RuntimeError("原版输入核心响应超出大小限制")
            line, pending = pending.split(b"\n", 1)
            return json.loads(line)

        def request(op: str, **fields) -> dict:
            nonlocal sequence
            sequence += 1
            payload = dict(op=op, session=1, epoch=1, seq=sequence, **fields)
            process.stdin.write((json.dumps(payload) + "\n").encode("utf-8"))
            process.stdin.flush()
            while True:
                reply = receive()
                if reply.get("seq") == sequence and reply.get("event") != "update":
                    if reply.get("error"):
                        raise RuntimeError(reply["error"])
                    return reply

        failure = None
        try:
            if receive().get("event") != "ready":
                raise RuntimeError("原版输入核心未进入就绪状态")
            request("hotword_list")
            request("open")
            response = None
            for key in "nihao":
                response = request("key", key=key)
            if not response or not response.get("candidates"):
                raise RuntimeError("测试输入 nihao 未返回候选词")
            expected = response["candidates"][0]
            selected = request("select", index=0, revision=response["revision"])
            if selected.get("commits") != [expected] or selected.get("preedit"):
                raise RuntimeError("候选词上屏校验失败")
            request("reset")
            for key in "riqi":
                response = request("key", key=key)
            if not response or not response.get("candidates"):
                raise RuntimeError("日期候选自检未返回候选词")
            request("reset")
            # HotWord struct write ABI: add a probe word and confirm the core
            # stores it, then remove it again (the read direction is covered
            # by every hotword_list this probe already issued).
            added = request("hotword_set", key="wetypexsm", words="烟测自检词")
            entry = next(
                (item for item in added.get("hotwords") or []
                 if item.get("key") == "wetypexsm"), None)
            if not entry or entry.get("words") != "烟测自检词":
                raise RuntimeError("热词写入校验失败：新词未出现在常用语列表")
            request("hotword_set", id=entry["id"], key="", words="")
            if any(item.get("key") == "wetypexsm"
                   for item in request("hotword_list").get("hotwords") or []):
                raise RuntimeError("热词删除校验失败")
            # Group-sync config write ABI (fixed offset inside the core's
            # config struct): exercised at boot via WETYPE_GROUP_ID and again
            # by this request, which also verifies the echoed group state.
            synced = request("group_sync", group_id=1, func_switch=1,
                             hotword_version=0)
            if (not synced.get("requested") or synced.get("group_id") != 1 or
                    synced.get("func_switch") != 1 or
                    synced.get("hotword_version") != 0):
                raise RuntimeError("设备组同步 ABI 校验失败")
        except (OSError, ValueError, KeyError, RuntimeError) as error:
            failure = str(error)
        finally:
            try:
                process.stdin.close()
            except OSError:
                pass
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
            try:
                process.stdout.close()
            except OSError:
                pass
        if failure or process.returncode:
            errors.seek(0)
            detail = errors.read().decode("utf-8", "replace").strip()
            return False, f"{failure or ''}\n{detail}".strip()
    return True, ""


def validate_runtime(check_transport: bool = False) -> dict:
    result = inspect_runtime()
    if result["missing_runtime"]:
        result.update(core_ready=False, core_error="运行时文件缺失", transport_checked=False)
        return result

    support = paths.support_dir()
    for name in ("wetypex-engine-host", "locale.so", "libkqueue.so", "wcwss_bridge.so"):
        if not (support / name).is_file():
            result.update(core_ready=False, core_error=f"缺少宿主组件: {support / name}", transport_checked=False)
            return result
    if not paths.sandbox_binary():
        result.update(core_ready=False, core_error="未安装 bubblewrap (bwrap)", transport_checked=False)
        return result

    try:
        caps = account.network_info()
    except RuntimeError as error:
        result.update(core_ready=False, core_error=str(error), transport_checked=False)
        return result

    if not caps.get("execution_ready"):
        result.update(core_ready=False, core_error="CPU 缺少必需的 AVX + (AES-NI 或 AVX2) 指令集", transport_checked=False)
        return result
    if not caps.get("utf8_json"):
        result.update(core_ready=False, core_error="UTF-8 JSON 编解码自检失败", transport_checked=False)
        return result
    if check_transport and not (caps.get("ws") and caps.get("wss")):
        result.update(core_ready=False, core_error="系统 libcurl 缺少 WS/WSS 协议支持", transport_checked=False)
        return result

    with tempfile.TemporaryDirectory(prefix=".wetypex-check-") as work:
        # Offline sandbox. The env boots the core exactly like the networked
        # production backend (login ABI, group-sync config write, cloud-capable
        # sessions) while --unshare-net keeps every network attempt a fast
        # local failure with no traffic leaving the machine.
        cmd = paths.bwrap_cmd(
            paths.runtime_dir(),
            support,
            pathlib.Path(work),
            network=False,
            extra_env={
                "WETYPE_NETWORK_LIVE": "1",
                "WETYPE_GROUP_ID": "1",
                "WETYPE_GROUP_FUNCTIONS": "1",
                "WETYPE_HOTWORD_VERSION": "0",
            },
            host_args=["/input", "serve"],
        )
        ok, err = _probe_core(cmd)
        result.update(core_ready=ok, core_error="" if ok else err, transport_checked=check_transport)
    return result
