#!/usr/bin/env python3
"""Prepare and verify the single pinned 3.0.3.697 x86-64 original runtime."""
import argparse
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
import urllib.request
import zipfile

HERE = pathlib.Path(__file__).resolve().parent
PROFILE_PATH = HERE / "runtime-profiles.json"
ALLOWED_HOSTS = {"download.weread.qq.com", "dldir1.qq.com", "dldir1v6.qq.com"}
REQUIRED_RUNTIME_FILES = (
    "image.macho",
    "manifest.txt",
    "symbols.txt",
    "dicts.txt",
    "runtime.json",
)


def load_profile():
    return json.loads(PROFILE_PATH.read_text(encoding="utf-8"))


def data_root():
    base = os.environ.get("XDG_DATA_HOME") or str(pathlib.Path.home() / ".local/share")
    return pathlib.Path(base) / "wetypex-slim"


def runtime_dir():
    return pathlib.Path(os.environ.get("WETYPE_RUNTIME_DIR") or data_root() / "runtime")


def sha256_file(path):
    digest = hashlib.sha256()
    with pathlib.Path(path).open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def verify_url(url):
    from urllib.parse import urlparse
    parsed = urlparse(url)
    if parsed.scheme != "https" or parsed.hostname not in ALLOWED_HOSTS:
        raise ValueError(f"disallowed download URL: {url}")


def download_archive(url, expected_sha256, destination):
    verify_url(url)
    print(f"Downloading {url}", flush=True)
    request = urllib.request.Request(url, headers={"User-Agent": "WeTypeX-Setup/1.0"})
    partial = destination.with_suffix(destination.suffix + ".part")
    digest = hashlib.sha256()
    downloaded = 0
    next_report = 32 * 1024 * 1024
    with urllib.request.urlopen(request, timeout=120) as response, partial.open("wb") as out:
        verify_url(response.geturl())
        while True:
            chunk = response.read(1024 * 1024)
            if not chunk:
                break
            out.write(chunk)
            digest.update(chunk)
            downloaded += len(chunk)
            if downloaded >= next_report:
                print(f"Downloaded: {downloaded // (1024 * 1024)} MiB", flush=True)
                next_report += 32 * 1024 * 1024
    actual = digest.hexdigest()
    if actual != expected_sha256:
        partial.unlink(missing_ok=True)
        raise ValueError(f"archive SHA-256 mismatch: expected {expected_sha256}, got {actual}")
    partial.replace(destination)


def prepare_from_archive(archive_path, target, profile):
    actual = sha256_file(archive_path)
    if actual != profile["sha256"]:
        raise ValueError(f"archive SHA-256 mismatch: expected {profile['sha256']}, got {actual}")

    target.parent.mkdir(parents=True, exist_ok=True)
    staging = pathlib.Path(tempfile.mkdtemp(prefix=".runtime-prepare-", dir=target.parent))
    try:
        resources = staging / "resources"
        resources.mkdir(parents=True, exist_ok=True)
        engine_spec = profile["engine"]
        with zipfile.ZipFile(archive_path) as archive:
            raw_binary = archive.read(engine_spec["member"])
            if hashlib.sha256(raw_binary).hexdigest() != engine_spec["sha256"]:
                raise ValueError("engine binary SHA-256 mismatch")
            (staging / "raw-engine").write_bytes(raw_binary)
            subprocess.run(
                [
                    sys.executable,
                    str(HERE / "prepare_macos_runtime.py"),
                    str(staging / "raw-engine"),
                    str(staging),
                    "--expected-sha256", engine_spec["sha256"],
                    "--architecture", "x86_64",
                ],
                check=True,
            )
            (staging / "raw-engine").unlink(missing_ok=True)
            if sha256_file(staging / "image.macho") != engine_spec["slice_sha256"]:
                raise ValueError("x86_64 Mach-O slice SHA-256 mismatch")

            dict_prefix = "WeType.app/Contents/Resources/"
            for name, meta in sorted(profile["dictionaries"].items()):
                payload = archive.read(dict_prefix + name)
                if len(payload) != meta["size"] or hashlib.sha256(payload).hexdigest() != meta["sha256"]:
                    raise ValueError(f"dictionary verification failed: {name}")
                (resources / name).write_bytes(payload)
            rows = json.loads((resources / "index.json").read_text(encoding="utf-8"))
            dict_lines = [
                f"{row['type']} {row['version']} {row['name']}"
                for row in rows
                if not row.get("is_cell") and (resources / row["name"]).is_file()
            ]
            if not dict_lines:
                raise ValueError("no dictionary entries found in index.json")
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


def inspect_runtime(target, profile):
    missing = [name for name in REQUIRED_RUNTIME_FILES if not (target / name).is_file()]
    if not (target / "resources").is_dir():
        missing.append("resources/")
    else:
        for name in profile["dictionaries"]:
            if not (target / "resources" / name).is_file():
                missing.append(f"resources/{name}")
    version = ""
    meta_path = target / "runtime.json"
    if meta_path.is_file():
        try:
            version = str(json.loads(meta_path.read_text(encoding="utf-8")).get("version", ""))
        except (OSError, ValueError):
            version = ""
    return version, missing


def probe_core(command, timeout=25):
    cmd = list(command)
    cmd[-1] = "serve"
    with tempfile.TemporaryFile() as errors:
        process = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                   stderr=errors, env={})
        pending = b""
        deadline = time.monotonic() + timeout
        sequence = 0

        def receive():
            nonlocal pending
            while b"\n" not in pending:
                remaining = deadline - time.monotonic()
                if remaining <= 0 or not select.select([process.stdout], [], [], remaining)[0]:
                    raise RuntimeError("original core protocol timed out")
                block = os.read(process.stdout.fileno(), 65536)
                if not block:
                    raise RuntimeError("original core closed its protocol")
                pending += block
                if len(pending) > 4 * 1024 * 1024:
                    raise RuntimeError("original core reply exceeded its limit")
            line, pending = pending.split(b"\n", 1)
            return json.loads(line)

        def request(op, **fields):
            nonlocal sequence
            sequence += 1
            payload = dict(op=op, session=1, epoch=1, seq=sequence, **fields)
            process.stdin.write((json.dumps(payload) + "\n").encode())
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
                raise RuntimeError("original core did not become ready")
            request("hotword_list")
            request("open")
            response = None
            for key in "nihao":
                response = request("key", key=key)
            if not response or not response.get("candidates"):
                raise RuntimeError("original core generated no candidates for nihao")
            expected = response["candidates"][0]
            selected = request("select", index=0, revision=response["revision"])
            if selected.get("commits") != [expected] or selected.get("preedit"):
                raise RuntimeError("candidate selection did not commit cleanly")
            request("reset")
            for key in "riqi":
                response = request("key", key=key)
            if not response or not response.get("candidates"):
                raise RuntimeError("calendar candidate check returned no candidates")
            request("reset")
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
            return False, (failure or "") + "\n" + errors.read().decode("utf-8", "replace")
    return True, ""


def validate_runtime(target, check_transport=False):
    support = pathlib.Path(os.environ.get("WETYPE_SUPPORT_DIR", "/usr/lib64/wetypex-slim"))
    host = support / "wetypex-engine-host"
    for name in ("wetypex-engine-host", "locale.so", "libkqueue.so", "wcwss_bridge.so"):
        if not (support / name).is_file():
            return False, f"missing host component: {support / name}", False
    bwrap = shutil.which(os.environ.get("WETYPE_SANDBOX") or "bwrap")
    if not bwrap:
        return False, "bubblewrap (bwrap) is not installed", False

    info = subprocess.run([str(host), str(support), "network-info"],
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=10)
    if info.returncode:
        return False, info.stderr.decode("utf-8", "replace").strip() or "network-info failed", False
    caps = json.loads(info.stdout)
    if not caps.get("execution_ready"):
        return False, "CPU lacks required AVX + (AES-NI or AVX2) instructions", False
    if not caps.get("utf8_json"):
        return False, "UTF-8 JSON check failed", False
    if check_transport and not (caps.get("ws") and caps.get("wss")):
        return False, "libcurl bridge lacks WS/WSS support", False

    with tempfile.TemporaryDirectory(prefix=".wetypex-check-") as work:
        cmd = [
            bwrap, "--unshare-net", "--unshare-pid", "--die-with-parent",
            "--ro-bind", "/usr", "/usr", "--symlink", "usr/lib", "/lib",
            "--ro-bind-try", "/lib64", "/lib64", "--symlink", "usr/bin", "/bin",
            "--proc", "/proc", "--dev", "/dev", "--tmpfs", "/tmp",
            "--ro-bind", str(target), "/input",
            "--ro-bind", str(support), "/support",
            "--bind", work, "/work", "--chdir", "/work",
            "--setenv", "PATH", "/usr/bin", "--setenv", "HOME", "/work",
            "--setenv", "WETYPE_SUPPORT_DIR", "/support",
            "/support/wetypex-engine-host", "/input", "validate",
        ]
        ok, err = probe_core(cmd)
        if not ok:
            return False, err.strip(), check_transport
    return True, "", check_transport


def main():
    parser = argparse.ArgumentParser(prog="wetypex setup", description="WeTypeX runtime setup (x86_64)")
    parser.add_argument("--download", action="store_true", help="download official macOS x86_64 ZIP")
    parser.add_argument("--accept-upstream-license", action="store_true")
    parser.add_argument("--archive", help="prepare runtime from a local official ZIP")
    parser.add_argument("--check", action="store_true", help="validate prepared runtime with original core")
    parser.add_argument("--transport", action="store_true", help="also verify WS/WSS transport bridge")
    parser.add_argument("--status", action="store_true", help="show current runtime status")
    args = parser.parse_args()

    profile = load_profile()
    target = runtime_dir()

    if args.download or args.archive:
        if not args.accept_upstream_license:
            raise SystemExit("Pass --accept-upstream-license to confirm acceptance of upstream terms.")
        if args.archive:
            prepare_from_archive(pathlib.Path(args.archive), target, profile)
        else:
            with tempfile.TemporaryDirectory(prefix=".wetypex-dl-") as tmp:
                archive = pathlib.Path(tmp) / "WeType_3.0.3_697.zip"
                download_archive(profile["url"], profile["sha256"], archive)
                prepare_from_archive(archive, target, profile)

    version, missing = inspect_runtime(target, profile)
    result = {
        "runtime": str(target),
        "architecture": "x86_64",
        "supported_runtime_version": profile["version"],
        "runtime_version": version,
        "runtime_installed": not missing,
        "missing_runtime": missing,
    }
    if args.check:
        if missing:
            result.update(core_ready=False, core_error="runtime files missing", transport_checked=False)
            print(json.dumps(result, indent=2, ensure_ascii=False))
            raise SystemExit(1)
        ok, err, transport_checked = validate_runtime(target, args.transport)
        result.update(core_ready=ok, core_error=err, transport_checked=transport_checked)
        print(json.dumps(result, indent=2, ensure_ascii=False))
        raise SystemExit(0 if ok else 1)

    print(json.dumps(result, indent=2, ensure_ascii=False))
    if not (args.status or args.download or args.archive):
        raise SystemExit(0 if not missing else 1)


if __name__ == "__main__":
    main()
