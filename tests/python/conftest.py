"""Shared fixtures: import path setup and per-test path isolation."""
import shutil
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[2]
SCRIPTS_DIR = REPO_ROOT / "scripts"

# The production package lives at scripts/wetypex_cli (installed into
# /usr/share/wetypex-slim as a plain package); make it importable from a checkout.
if str(SCRIPTS_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPTS_DIR))


@pytest.fixture(scope="session")
def repo_root() -> Path:
    return REPO_ROOT


@pytest.fixture(autouse=True)
def isolated_environment(tmp_path, monkeypatch):
    """Point every wetypex_cli path override at a throwaway directory.

    All production helpers resolve their locations from these environment
    variables at call time, so tests can never touch real user state.
    """
    monkeypatch.setenv("XDG_CONFIG_HOME", str(tmp_path / "config"))
    monkeypatch.setenv("XDG_DATA_HOME", str(tmp_path / "data"))
    monkeypatch.setenv("WETYPE_RUNTIME_DIR", str(tmp_path / "runtime"))
    monkeypatch.setenv("WETYPE_STATE_DIR", str(tmp_path / "state"))
    monkeypatch.setenv("WETYPE_ACCOUNT_STATE_DIR", str(tmp_path / "account"))
    monkeypatch.setenv("WETYPE_SUPPORT_DIR", str(tmp_path / "support"))
    # bwrap is not needed for these tests; any executable stands in for it.
    monkeypatch.setenv("WETYPE_SANDBOX", shutil.which("true") or "/bin/true")
    yield
