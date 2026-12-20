"""Runtime upgrade path guards: download allowlist and SHA-256 verification.

`runtime install` runs only a handful of times per year. A regression here
surfaces exactly on the day the input method is broken and needs repairing,
so the whole path is covered by mocks -- no real network is ever touched.
"""
import hashlib
import json
import urllib.request

import pytest

from wetypex_cli import runtime


# ---------------------------------------------------------------------------
# Download URL allowlist
# ---------------------------------------------------------------------------

@pytest.mark.parametrize("host", sorted(runtime.ALLOWED_HOSTS))
def test_verify_url_accepts_official_hosts(host):
    runtime._verify_url(f"https://{host}/app/WeType.zip")


def test_verify_url_rejects_unlisted_host():
    with pytest.raises(ValueError, match="不允许的下载域名"):
        runtime._verify_url("https://evil.example.com/WeType.zip")


def test_verify_url_rejects_plain_http():
    with pytest.raises(ValueError, match="不允许的下载域名"):
        runtime._verify_url("http://download.weread.qq.com/WeType.zip")


def test_verify_url_rejects_cdntips_without_cdn_flag():
    with pytest.raises(ValueError, match="不允许的下载域名"):
        runtime._verify_url("https://dldir1.cdntips.net/dldir1.qq.com/WeType.zip")


def test_verify_url_cdntips_redirect_requires_allowed_prefix():
    # Redirects are only trusted when the path keeps the official prefix.
    runtime._verify_url(
        "https://dldir1.cdntips.net/dldir1.qq.com/WeType.zip", allow_cdn=True
    )
    with pytest.raises(ValueError, match="不允许的下载域名"):
        runtime._verify_url(
            "https://dldir1.cdntips.net/somewhere-else/WeType.zip", allow_cdn=True
        )


# ---------------------------------------------------------------------------
# Archive download and integrity
# ---------------------------------------------------------------------------

def _install_fake_transport(monkeypatch, payload: bytes, final_url: str):
    """Replace urllib's opener with an in-memory response."""
    class FakeResponse:
        def __init__(self):
            self._offset = 0

        def __enter__(self):
            return self

        def __exit__(self, *exc):
            return False

        def geturl(self):
            return final_url

        def read(self, size=-1):
            chunk = payload[self._offset:self._offset + size]
            self._offset += len(chunk)
            return chunk

    class FakeOpener:
        def __init__(self):
            self.request_url = None

        def open(self, request, timeout=None):
            self.request_url = request.full_url
            return FakeResponse()

    opener = FakeOpener()
    monkeypatch.setattr(urllib.request, "build_opener",
                        lambda *args, **kwargs: opener)
    return opener


def test_download_archive_writes_file_when_sha_matches(tmp_path, monkeypatch):
    payload = bytes(range(256)) * 4096
    destination = tmp_path / "WeType.zip"
    opener = _install_fake_transport(
        monkeypatch, payload, "https://download.weread.qq.com/WeType.zip")

    progress = []
    runtime._download_archive(
        "https://download.weread.qq.com/WeType.zip",
        hashlib.sha256(payload).hexdigest(),
        destination,
        progress_cb=progress.append,
    )

    assert destination.read_bytes() == payload
    assert not destination.with_suffix(destination.suffix + ".part").exists()
    assert opener.request_url == "https://download.weread.qq.com/WeType.zip"
    assert progress  # progress reporting fired at least once


def test_download_archive_rejects_sha_mismatch_and_cleans_partial(
        tmp_path, monkeypatch):
    payload = b"tampered archive bytes"
    destination = tmp_path / "WeType.zip"
    _install_fake_transport(
        monkeypatch, payload, "https://download.weread.qq.com/WeType.zip")

    with pytest.raises(ValueError, match="SHA-256 校验失败"):
        runtime._download_archive(
            "https://download.weread.qq.com/WeType.zip",
            hashlib.sha256(b"different content").hexdigest(),
            destination,
        )

    # A failed download must leave neither the destination nor the partial file.
    assert not destination.exists()
    assert not destination.with_suffix(destination.suffix + ".part").exists()


def test_download_archive_verifies_final_url_after_redirects(
        tmp_path, monkeypatch):
    payload = b"redirected payload"
    destination = tmp_path / "WeType.zip"
    # The opener reports where the request *ended up*; that final URL must
    # still be inside the allowlist even though the original one was fine.
    _install_fake_transport(
        monkeypatch, payload, "https://evil.example.com/WeType.zip")

    with pytest.raises(ValueError, match="不允许的下载域名"):
        runtime._download_archive(
            "https://download.weread.qq.com/WeType.zip",
            hashlib.sha256(payload).hexdigest(),
            destination,
        )
    assert not destination.exists()


def test_sha256_file_matches_hashlib(tmp_path):
    blob = b"engine image bytes"
    path = tmp_path / "image.bin"
    path.write_bytes(blob)
    assert runtime._sha256_file(path) == hashlib.sha256(blob).hexdigest()


# ---------------------------------------------------------------------------
# Pinned runtime profile integrity
# ---------------------------------------------------------------------------

def test_pinned_profile_stays_downloadable(repo_root):
    """The checked-in profile is the whole upgrade path; keep it coherent."""
    profile = json.loads(
        (repo_root / "data" / "runtime-profiles.json").read_text(encoding="utf-8"))

    # Pinned URL inside the allowlist.
    runtime._verify_url(profile["url"])

    def assert_digest(value):
        assert len(value) == 64
        int(value, 16)  # full 64-char hex digest

    assert_digest(profile["sha256"])
    assert_digest(profile["engine"]["sha256"])
    assert_digest(profile["engine"]["slice_sha256"])

    engine = profile["engine"]
    assert engine["member"].startswith("WeType.app/")
    # Every dictionary the installer extracts is pinned with size and digest.
    assert "index.json" in profile["dictionaries"]
    for meta in profile["dictionaries"].values():
        assert_digest(meta["sha256"])
        assert meta["size"] > 0
