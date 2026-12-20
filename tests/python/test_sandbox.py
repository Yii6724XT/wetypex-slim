"""Sandbox network posture guards: bwrap command shape and backend launch mode.

"单机模式可完全离线运行" is a security promise this project makes. If a refactor
silently drops --unshare-net or mis-reads the account identity, typing behaves
completely normally -- the regression is invisible. These tests pin the offline
guarantee; they do not try to describe the sandbox beyond that.
"""
import json
import os

import pytest

from wetypex_cli import backend, paths


def _flag_values(cmd, flag, count=1):
    """Every tuple of values following *flag* in the command line."""
    return [tuple(cmd[i + 1:i + 1 + count])
            for i, token in enumerate(cmd) if token == flag]


# ---------------------------------------------------------------------------
# bwrap command construction
# ---------------------------------------------------------------------------

def test_offline_sandbox_unshares_network(tmp_path):
    cmd = paths.bwrap_cmd(tmp_path / "runtime", tmp_path / "support",
                          tmp_path / "work")
    assert "--unshare-net" in cmd

    ro_binds = _flag_values(cmd, "--ro-bind", 2)
    assert (str(tmp_path / "runtime"), "/input") in ro_binds
    assert (str(tmp_path / "support"), "/support") in ro_binds
    # No network configuration may leak into the offline sandbox.
    assert not any(dst == "/etc/resolv.conf" for _, dst in ro_binds)
    assert ("/etc/resolv.conf", "/etc/resolv.conf") not in _flag_values(
        cmd, "--ro-bind-try", 2)

    assert _flag_values(cmd, "--bind", 2) == [(str(tmp_path / "work"), "/work")]
    assert ("HOME", "/work") in _flag_values(cmd, "--setenv", 2)
    assert ("WETYPE_SUPPORT_DIR", "/support") in _flag_values(cmd, "--setenv", 2)
    assert _flag_values(cmd, "--chdir") == [("/work",)]
    # The sandbox lands on the engine host in serve mode.
    assert cmd[-3:] == ["/support/wetypex-engine-host", "/input", "serve"]


def test_network_sandbox_binds_dns_and_certificates(tmp_path):
    cmd = paths.bwrap_cmd(tmp_path / "runtime", tmp_path / "support",
                          tmp_path / "work", network=True)
    assert "--unshare-net" not in cmd

    ro_binds = _flag_values(cmd, "--ro-bind", 2)
    assert ("/etc/resolv.conf", "/etc/resolv.conf") in ro_binds
    for name in ("/etc/ssl", "/etc/pki", "/etc/ca-certificates"):
        assert (name, name) in _flag_values(cmd, "--ro-bind-try", 2)
    assert cmd[-3:] == ["/support/wetypex-engine-host", "/input", "serve"]


def test_extra_env_and_host_args_are_forwarded(tmp_path):
    cmd = paths.bwrap_cmd(tmp_path / "runtime", tmp_path / "support",
                          tmp_path / "work", network=True,
                          extra_env={"WETYPE_CORE_UIN": "42", "TZ": "UTC"},
                          host_args=["/input", "network-info"])
    setenv = _flag_values(cmd, "--setenv", 2)
    assert ("WETYPE_CORE_UIN", "42") in setenv
    assert ("TZ", "UTC") in setenv
    assert cmd[-2:] == ["/input", "network-info"]


def test_missing_sandbox_binary_is_a_hard_error(tmp_path, monkeypatch):
    monkeypatch.setenv("WETYPE_SANDBOX", "wetypex-no-such-sandbox-binary")
    with pytest.raises(RuntimeError, match="bubblewrap"):
        paths.bwrap_cmd(tmp_path / "runtime", tmp_path / "support",
                        tmp_path / "work")


# ---------------------------------------------------------------------------
# Backend launch mode decision (scripts/wetypex-backend entry)
# ---------------------------------------------------------------------------

def _run_backend(monkeypatch, tmp_path, *, config=None, identity=None,
                 sync_state=None):
    """Drive backend.main() end to end, capturing the exec'd command.

    execvpe is intercepted so the test observes exactly the command line the
    real launcher would hand to bwrap -- including its network mode.
    """
    runtime_dir = tmp_path / "runtime"
    runtime_dir.mkdir(parents=True, exist_ok=True)
    (runtime_dir / "manifest.txt").write_text("stub manifest\n")

    config_dir = tmp_path / "config" / "wetypex-slim"
    config_dir.mkdir(parents=True, exist_ok=True)
    if config is not None:
        (config_dir / "config.json").write_text(
            json.dumps(config), encoding="utf-8")

    account_dir = tmp_path / "account"
    account_dir.mkdir(parents=True, exist_ok=True)
    if identity is not None:
        (account_dir / "identity.json").write_text(
            json.dumps(identity), encoding="utf-8")

    state_dir = tmp_path / "state"
    state_dir.mkdir(parents=True, exist_ok=True)
    if sync_state is not None:
        (state_dir / "sync-state.json").write_text(
            json.dumps(sync_state), encoding="utf-8")

    monkeypatch.setenv("WETYPE_DEBUG", "1")  # keep stderr connected
    captured = {}

    def fake_execvpe(program, args, env):
        captured.update(program=program, args=list(args), env=env)

    monkeypatch.setattr(os, "execvpe", fake_execvpe)
    old_umask = os.umask(0o077)
    try:
        backend.main()
    finally:
        os.umask(old_umask)
    return captured


def test_backend_stays_offline_without_identity(monkeypatch, tmp_path):
    captured = _run_backend(monkeypatch, tmp_path)
    assert "--unshare-net" in captured["args"]
    setenv = dict(_flag_values(captured["args"], "--setenv", 2))
    assert "WETYPE_NETWORK_LIVE" not in setenv


def test_backend_identity_opens_network_with_group_state(monkeypatch, tmp_path):
    captured = _run_backend(
        monkeypatch, tmp_path,
        identity={"uin": 4242, "device_code": "DEV-XYZ"},
        sync_state={"group_id": 7, "func_switch": 5, "hotword_version": 99},
    )
    args = captured["args"]
    assert "--unshare-net" not in args
    setenv = dict(_flag_values(args, "--setenv", 2))
    assert setenv["WETYPE_NETWORK_LIVE"] == "1"
    assert setenv["WETYPE_CORE_UIN"] == "4242"
    assert setenv["WETYPE_CORE_DEVICE_CODE"] == "DEV-XYZ"
    assert setenv["WETYPE_GROUP_ID"] == "7"
    assert setenv["WETYPE_GROUP_FUNCTIONS"] == "5"
    assert setenv["WETYPE_HOTWORD_VERSION"] == "99"
    assert args[-2:] == ["/input", "serve"]


def test_backend_standalone_overrides_identity(monkeypatch, tmp_path):
    captured = _run_backend(
        monkeypatch, tmp_path,
        config={"standalone": True},
        identity={"uin": 4242, "device_code": "DEV-XYZ"},
        sync_state={"group_id": 7, "func_switch": 5, "hotword_version": 99},
    )
    assert "--unshare-net" in captured["args"]
    setenv = dict(_flag_values(captured["args"], "--setenv", 2))
    assert "WETYPE_NETWORK_LIVE" not in setenv


def test_backend_incomplete_identity_stays_offline(monkeypatch, tmp_path):
    captured = _run_backend(
        monkeypatch, tmp_path,
        identity={"uin": 4242},  # paired but missing device_code
        sync_state={"group_id": 7, "func_switch": 5, "hotword_version": 99},
    )
    assert "--unshare-net" in captured["args"]
    setenv = dict(_flag_values(captured["args"], "--setenv", 2))
    assert "WETYPE_NETWORK_LIVE" not in setenv


def test_backend_refuses_to_launch_without_runtime(monkeypatch, tmp_path):
    # No runtime manifest: exit 78 instead of spawning anything.
    with pytest.raises(SystemExit) as excinfo:
        backend.main()
    assert excinfo.value.code == 78
