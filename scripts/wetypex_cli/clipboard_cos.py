"""AES-128-CTR encryption and Tencent COS image upload/download helpers."""
import base64
import ctypes
import ctypes.util
import hashlib
import http.client
import json
import os
import re
import sys
import time
import urllib.error
import urllib.parse
import urllib.request

from . import account

MAX_IMAGE_BYTES = account.MAX_IMAGE_BYTES
MAX_COS_JSON_BYTES = account.MAX_COS_JSON_BYTES
_libcrypto_cache = None


def _load_libcrypto():
    global _libcrypto_cache
    if _libcrypto_cache is not None:
        return _libcrypto_cache
    candidates = ["libcrypto.so.4", "libcrypto.so.3", "libcrypto.so.1.1"]
    found = ctypes.util.find_library("crypto")
    if found and found not in candidates:
        candidates.append(found)
    lib = None
    for name in candidates:
        try:
            lib = ctypes.CDLL(name)
            break
        except OSError:
            continue
    if lib is None:
        raise RuntimeError("OpenSSL libcrypto is unavailable")
    lib.EVP_CIPHER_CTX_new.argtypes = []
    lib.EVP_CIPHER_CTX_new.restype = ctypes.c_void_p
    lib.EVP_CIPHER_CTX_free.argtypes = [ctypes.c_void_p]
    lib.EVP_CIPHER_CTX_free.restype = None
    lib.EVP_aes_128_ctr.argtypes = []
    lib.EVP_aes_128_ctr.restype = ctypes.c_void_p
    lib.EVP_CipherInit_ex.argtypes = [
        ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p,
        ctypes.c_void_p, ctypes.c_void_p, ctypes.c_int,
    ]
    lib.EVP_CipherInit_ex.restype = ctypes.c_int
    lib.EVP_CipherUpdate.argtypes = [
        ctypes.c_void_p, ctypes.c_void_p, ctypes.POINTER(ctypes.c_int),
        ctypes.c_void_p, ctypes.c_int,
    ]
    lib.EVP_CipherUpdate.restype = ctypes.c_int
    lib.EVP_CipherFinal_ex.argtypes = [
        ctypes.c_void_p, ctypes.c_void_p, ctypes.POINTER(ctypes.c_int),
    ]
    lib.EVP_CipherFinal_ex.restype = ctypes.c_int
    _libcrypto_cache = lib
    return lib


def aes_128_ctr(key: bytes, data: bytes, encrypt: bool = True) -> bytes:
    """Encrypt or decrypt bytes with AES-128-CTR using key as both key and IV."""
    if len(key) != 16:
        raise ValueError("AES-128-CTR key must be 16 bytes")
    if not data:
        return b""
    lib = _load_libcrypto()
    ctx = lib.EVP_CIPHER_CTX_new()
    if not ctx:
        raise RuntimeError("EVP_CIPHER_CTX_new failed")
    try:
        key_buf = (ctypes.c_ubyte * 16).from_buffer_copy(key)
        in_buf = (ctypes.c_ubyte * len(data)).from_buffer_copy(data)
        out_buf = (ctypes.c_ubyte * (len(data) + 16))()
        out_len = ctypes.c_int(0)
        final_len = ctypes.c_int(0)
        if lib.EVP_CipherInit_ex(
            ctx, lib.EVP_aes_128_ctr(), None, key_buf, key_buf, 1 if encrypt else 0
        ) != 1:
            raise RuntimeError("EVP_CipherInit_ex failed")
        if lib.EVP_CipherUpdate(
            ctx, out_buf, ctypes.byref(out_len), in_buf, len(data)
        ) != 1:
            raise RuntimeError("EVP_CipherUpdate failed")
        if lib.EVP_CipherFinal_ex(
            ctx,
            ctypes.cast(ctypes.addressof(out_buf) + out_len.value, ctypes.c_void_p),
            ctypes.byref(final_len),
        ) != 1:
            raise RuntimeError("EVP_CipherFinal_ex failed")
        return bytes(out_buf[:out_len.value + final_len.value])
    finally:
        lib.EVP_CIPHER_CTX_free(ctx)


def _clipboard_md5(data: bytes) -> str:
    # MD5 is the checksum carried by this protocol.
    if sys.version_info >= (3, 9):
        return hashlib.md5(data, usedforsecurity=False).hexdigest()
    return hashlib.md5(data).hexdigest()


def _is_allowed_cos_url(url: str) -> bool:
    if (not isinstance(url, str) or not url or len(url) > 4096 or
            not url.isascii() or any(ord(c) <= 32 or ord(c) == 127 for c in url)):
        return False
    try:
        parsed = urllib.parse.urlsplit(url)
        return (
            parsed.scheme == "https"
            and parsed.port in (None, 443)
            and parsed.username is None
            and parsed.password is None
            and not parsed.fragment
            and len(parsed.path) > 1
            and re.fullmatch(
                r"(?:[a-z0-9-]+\.)?cos\.[a-z0-9-]+\.myqcloud\.com",
                parsed.hostname or "",
            ) is not None
        )
    except ValueError:
        return False


class _CosRedirectHandler(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        # A presigned request binds the method and object URL.
        return None


def _cos_request(url: str, ciphertext: bytes | None = None):
    if not _is_allowed_cos_url(url):
        raise ValueError("disallowed COS URL")
    opener = urllib.request.build_opener(_CosRedirectHandler)
    request = urllib.request.Request(
        url, data=ciphertext, method="GET" if ciphertext is None else "PUT"
    )
    return opener.open(request, timeout=10)


def _cos_download(url: str) -> bytearray:
    deadline = time.monotonic() + 20
    with _cos_request(url) as response:
        content_length = response.headers.get("Content-Length")
        if content_length is not None:
            if not content_length.isdecimal() or len(content_length) > 10:
                raise ValueError("invalid COS content length")
            if not 0 < int(content_length) <= MAX_IMAGE_BYTES:
                raise ValueError("COS payload exceeds limit")
        payload = bytearray()
        while True:
            if time.monotonic() > deadline:
                raise TimeoutError("COS image download timed out")
            chunk = response.read1(min(65536, MAX_IMAGE_BYTES + 1 - len(payload)))
            if not chunk:
                break
            payload.extend(chunk)
            if len(payload) > MAX_IMAGE_BYTES:
                raise ValueError("COS payload exceeds limit")
        if content_length is not None and len(payload) != int(content_length):
            raise ConnectionError("incomplete COS image download")
        return payload


def upload_image_cos(group_id: int, png_bytes: bytes, still_matches_fn) -> dict | None:
    """Upload AES-128-CTR encrypted PNG to COS and notify the group as type 6."""
    try:
        md5_hex = _clipboard_md5(png_bytes)
        key = os.urandom(16)
        object_name = f"linux_{os.urandom(8).hex()}.png"
        ciphertext = aes_128_ctr(key, png_bytes, encrypt=True)
    except (OSError, RuntimeError, ValueError, AttributeError):
        return None
    param = json.dumps({"log_fully_custom_path": object_name})
    try:
        token = account.apply_cos_token(param)
    except (OSError, RuntimeError, ValueError):
        return None
    if not token.get("ok"):
        return None
    upload_url = token.get("upload_url", "")
    download_url = token.get("download_url", "")
    if not _is_allowed_cos_url(upload_url) or not _is_allowed_cos_url(download_url):
        return None
    limit_kb = token.get("file_size_limit_in_kb", 0)
    if type(limit_kb) is not int or limit_kb < 0:
        return None
    if limit_kb > 0 and len(ciphertext) > limit_kb * 1024:
        return None
    try:
        with _cos_request(upload_url, ciphertext):
            pass
    except (OSError, http.client.HTTPException, ValueError):
        return None
    if not still_matches_fn():
        return {"ok": False}
    descriptor = {
        "version": 1,
        "path": download_url,
        "md5": md5_hex,
        "key": base64.b64encode(key).decode("ascii"),
    }
    try:
        return account.send_image_cos(group_id, json.dumps(descriptor).encode("utf-8"))
    except (OSError, RuntimeError, ValueError):
        return {"ok": False}


def decode_remote_image(remote_type: int, remote_binary: str) -> tuple[bytes, bool]:
    """Decode inline or COS-encrypted remote image bytes.

    Returns (bytes_or_empty, permanent_skip_on_empty).
    """
    if len(remote_binary) > ((MAX_IMAGE_BYTES + 2) // 3) * 4:
        return b"", True
    try:
        raw = base64.b64decode(remote_binary, validate=True)
    except (ValueError, base64.binascii.Error):
        return b"", True
    if remote_type == 6 and raw.lstrip().startswith(b"{"):
        if len(raw) > MAX_COS_JSON_BYTES:
            return b"", True
        try:
            meta = json.loads(raw.decode("utf-8"))
        except (UnicodeDecodeError, json.JSONDecodeError, RecursionError):
            return b"", True
        if (not isinstance(meta, dict) or type(meta.get("version")) is not int or
                meta["version"] != 1):
            return b"", True
        path = meta.get("path", "")
        key_b64 = meta.get("key", "")
        expected_md5 = meta.get("md5", "")
        if (not _is_allowed_cos_url(path) or not isinstance(key_b64, str) or
                len(key_b64) != 24 or not isinstance(expected_md5, str) or
                not re.fullmatch(r"[0-9a-fA-F]{32}", expected_md5)):
            return b"", True
        try:
            key = base64.b64decode(key_b64, validate=True)
        except (ValueError, base64.binascii.Error):
            return b"", True
        if len(key) != 16:
            return b"", True
        try:
            ciphertext = _cos_download(path)
        except urllib.error.HTTPError as error:
            return b"", error.code < 500 and error.code not in (408, 429)
        except (OSError, http.client.HTTPException):
            return b"", False
        except ValueError:
            return b"", True
        try:
            raw = aes_128_ctr(key, ciphertext, encrypt=False)
            if _clipboard_md5(raw) != expected_md5.lower():
                return b"", True
        except (OSError, RuntimeError, ValueError, AttributeError):
            return b"", True
    if not (0 < len(raw) <= MAX_IMAGE_BYTES):
        return b"", True
    return raw, True
