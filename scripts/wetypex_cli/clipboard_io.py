"""Wayland/X11 clipboard read/write abstraction avoiding focus-stealing surfaces."""
import hashlib
import os
import re
import select
import shutil
import subprocess
import tempfile
import time

from . import account, paths

MAX_IMAGE_BYTES = account.MAX_IMAGE_BYTES

_wl_copy = shutil.which("wl-copy") if os.environ.get("WAYLAND_DISPLAY") else None
_wl_paste = shutil.which("wl-paste") if os.environ.get("WAYLAND_DISPLAY") else None
_clipboard_owner = None
_x11_environment_cache = None
_x11_retry_at = 0.0
_needs_visible_surface = None


def clipboard_helper() -> str:
    return os.environ.get("WETYPE_CLIPBOARD_HELPER") or str(paths.support_dir() / "wetypex-clipboard-set")


def clipboard_command(arguments: list[str], environment: dict, input: bytes | None = None):
    try:
        return subprocess.run(
            arguments,
            capture_output=True,
            timeout=4,
            env=environment,
            input=input,
        )
    except (OSError, subprocess.TimeoutExpired):
        return None


def _wl_clipboard_protocols(program: str, environment: dict) -> set[str] | None:
    result = clipboard_command([program, "--version"], environment)
    if result is None or result.returncode != 0:
        return None
    match = re.search(rb"wl-clipboard (\d+)\.(\d+)", result.stdout)
    if not match:
        return None
    version = tuple(int(part) for part in match.groups())
    supported = set()
    if version >= (2, 0):
        supported.add("zwlr_data_control_manager_v1")
    if version >= (2, 3):
        supported.add("ext_data_control_manager_v1")
    return supported


def _detect_visible_surface(environment: dict) -> bool | None:
    if not environment.get("WAYLAND_DISPLAY"):
        return False
    if not _wl_paste or not _wl_copy:
        return True
    result = clipboard_command(
        [clipboard_helper(), "--wayland-clipboard-protocols"], environment
    )
    if result is None or result.returncode != 0:
        return None
    advertised = set(result.stdout.decode("ascii", "replace").splitlines())
    if not advertised:
        return True
    supported = set(advertised)
    for program in (_wl_paste, _wl_copy):
        protocols = _wl_clipboard_protocols(program, environment)
        if protocols is None:
            return None
        supported.intersection_update(protocols)
    return not supported


def surface_required(environment: dict) -> bool:
    global _needs_visible_surface
    if _needs_visible_surface is None:
        _needs_visible_surface = _detect_visible_surface(environment)
    return _needs_visible_surface is not False


def _x11_environment(environment: dict) -> dict | None:
    global _x11_environment_cache, _x11_retry_at
    if _x11_environment_cache is not None:
        return _x11_environment_cache
    if time.monotonic() < _x11_retry_at:
        return None
    _x11_retry_at = time.monotonic() + 30
    if not environment.get("DISPLAY"):
        return None
    candidate = dict(environment)
    candidate["QT_QPA_PLATFORM"] = "xcb"
    probe = clipboard_command([clipboard_helper(), "--read-image"], candidate)
    if probe is None or probe.returncode not in (0, 1):
        return None
    _x11_environment_cache = candidate
    return _x11_environment_cache


def _read_via_qt(environment: dict, *, reset_x11_on_error: bool = False):
    global _x11_environment_cache
    helper = clipboard_helper()
    image = clipboard_command([helper, "--read-image"], environment)
    if image and image.returncode == 0 and 0 < len(image.stdout) <= MAX_IMAGE_BYTES:
        return "image", image.stdout, hashlib.sha256(image.stdout).hexdigest()
    if image is None or image.returncode not in (0, 1):
        if reset_x11_on_error:
            _x11_environment_cache = None
        return None
    text = clipboard_command([helper, "--read-text"], environment)
    if text and text.returncode == 0 and 0 < len(text.stdout) <= 16384:
        try:
            text.stdout.decode("utf-8")
        except UnicodeDecodeError:
            return None
        return "text", text.stdout, hashlib.sha256(text.stdout).hexdigest()
    if text is None or text.returncode != 1:
        if reset_x11_on_error:
            _x11_environment_cache = None
        return None
    return "empty", b"", hashlib.sha256(b"").hexdigest()


def local_clipboard(environment: dict):
    """Return (kind, bytes, sha256_hex) for the single native clipboard item."""
    if surface_required(environment):
        x11 = _x11_environment(environment)
        if x11 is None:
            return None
        return _read_via_qt(x11, reset_x11_on_error=True)
    if _wl_paste:
        advertised = clipboard_command([_wl_paste, "--list-types"], environment)
        if (advertised is not None and advertised.returncode == 1 and
                not advertised.stdout and
                advertised.stderr.strip() == b"Nothing is copied"):
            return "empty", b"", hashlib.sha256(b"").hexdigest()
        if not advertised or advertised.returncode != 0:
            return None
        types = advertised.stdout.decode("utf-8", "replace").splitlines()
        if "image/png" in types:
            result = clipboard_command(
                [_wl_paste, "--no-newline", "--type", "image/png"], environment
            )
            if result and result.returncode == 0 and 0 < len(result.stdout) <= MAX_IMAGE_BYTES:
                return "image", result.stdout, hashlib.sha256(result.stdout).hexdigest()
            return None
        if any(item.startswith("text/") or item in ("UTF8_STRING", "STRING")
               for item in types):
            arguments = [_wl_paste, "--no-newline"]
            utf8_type = next(
                (item for item in types if item.lower() in
                 ("text/plain;charset=utf-8", "utf8_string")),
                None,
            )
            if utf8_type:
                arguments += ["--type", utf8_type]
            result = clipboard_command(arguments, environment)
            if result and result.returncode == 0 and len(result.stdout) <= 16384:
                if not result.stdout:
                    return "empty", b"", hashlib.sha256(b"").hexdigest()
                try:
                    result.stdout.decode("utf-8")
                except UnicodeDecodeError:
                    return None
                return "text", result.stdout, hashlib.sha256(result.stdout).hexdigest()
            return None
        return "empty", b"", hashlib.sha256(b"").hexdigest()

    return _read_via_qt(environment, reset_x11_on_error=False)


def stop_clipboard_owner() -> None:
    global _clipboard_owner
    if _clipboard_owner and _clipboard_owner.poll() is None:
        _clipboard_owner.terminate()
        try:
            _clipboard_owner.wait(timeout=1)
        except subprocess.TimeoutExpired:
            _clipboard_owner.kill()
            _clipboard_owner.wait()
    _clipboard_owner = None


def clipboard_matches(expected, environment: dict) -> bool:
    current = local_clipboard(environment)
    return (
        current is not None
        and current[0] == expected[0]
        and current[2] == expected[2]
    )


def normalize_image(image_bytes: bytes, environment: dict) -> tuple[bytes, bool]:
    """Normalize remote PNG via Qt helper. Returns (bytes_or_empty, permanent_skip)."""
    normalized = clipboard_command(
        [clipboard_helper(), "--normalize-image"],
        environment=environment,
        input=image_bytes,
    )
    if normalized is None:
        return b"", False
    if normalized.returncode != 0 or not normalized.stdout or len(normalized.stdout) > MAX_IMAGE_BYTES:
        return b"", True
    return normalized.stdout, False


def set_remote_clipboard(kind: str, content: bytes, environment: dict, expected=None) -> bool:
    global _clipboard_owner, _x11_environment_cache
    if expected is not None and not clipboard_matches(expected, environment):
        return False
    needs_surface = surface_required(environment)
    if needs_surface:
        environment = _x11_environment(environment)
        if environment is None:
            return False
    if _wl_copy and not needs_surface:
        mime = "image/png" if kind == "image" else "text/plain;charset=utf-8"
        try:
            result = subprocess.run(
                [_wl_copy, "--type", mime],
                input=content,
                timeout=4,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                env=environment,
            )
        except (OSError, subprocess.TimeoutExpired):
            return False
        if result.returncode != 0:
            return False
        stop_clipboard_owner()
        return True
    owner = None
    try:
        arguments = [clipboard_helper(), "--notify-ready"]
        if kind == "image":
            arguments.append("--image")
        with tempfile.TemporaryFile() as payload:
            payload.write(content)
            payload.seek(0)
            owner = subprocess.Popen(
                arguments,
                stdin=payload,
                stdout=subprocess.PIPE,
                stderr=subprocess.DEVNULL,
                env=environment,
            )
        readable, _, _ = select.select([owner.stdout], [], [], 4)
        ready = bool(readable and owner.stdout.readline() == b"ready\n")
    except OSError:
        ready = False
    if not ready:
        if needs_surface:
            _x11_environment_cache = None
        if owner:
            if owner.poll() is None:
                owner.kill()
            owner.wait()
        return False
    owner.stdout.close()
    stop_clipboard_owner()
    _clipboard_owner = owner
    return True
