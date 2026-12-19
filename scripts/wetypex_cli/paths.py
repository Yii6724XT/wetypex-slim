"""Shared paths, atomic JSON helpers, and Bubblewrap sandbox builder."""
import json
import os
import pathlib
import shutil


APP_DIR = "wetypex-slim"
DEFAULT_SUPPORT_DIR = "/usr/lib64/wetypex-slim"
DEFAULT_DATA_DIR = "/usr/share/wetypex-slim"


def support_dir() -> pathlib.Path:
    return pathlib.Path(os.environ.get("WETYPE_SUPPORT_DIR") or DEFAULT_SUPPORT_DIR)


def data_dir() -> pathlib.Path:
    override = os.environ.get("WETYPE_DATA_DIR")
    if override:
        return pathlib.Path(override)
    installed = pathlib.Path(DEFAULT_DATA_DIR)
    if installed.is_dir():
        return installed
    return pathlib.Path(__file__).resolve().parent.parent


def sandbox_binary() -> str | None:
    return shutil.which(os.environ.get("WETYPE_SANDBOX") or "bwrap")


def config_path() -> pathlib.Path:
    config_home = os.environ.get("XDG_CONFIG_HOME")
    base = pathlib.Path(config_home) if config_home else pathlib.Path.home() / ".config"
    return base / APP_DIR / "config.json"


def data_root() -> pathlib.Path:
    data_home = os.environ.get("XDG_DATA_HOME")
    base = pathlib.Path(data_home) if data_home else pathlib.Path.home() / ".local/share"
    return base / APP_DIR


def runtime_dir() -> pathlib.Path:
    return pathlib.Path(os.environ.get("WETYPE_RUNTIME_DIR") or data_root() / "runtime")


def state_dir() -> pathlib.Path:
    return pathlib.Path(os.environ.get("WETYPE_STATE_DIR") or data_root() / "state")


def account_dir() -> pathlib.Path:
    return pathlib.Path(os.environ.get("WETYPE_ACCOUNT_STATE_DIR") or data_root() / "account")


def device_model() -> str:
    try:
        value = pathlib.Path("/sys/class/dmi/id/product_name").read_text(encoding="utf-8").strip()
    except OSError:
        value = ""
    return value or "LINUX"


def read_json(path: pathlib.Path, default=None):
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
        return data
    except (OSError, ValueError):
        return default


def write_json_atomic(path: pathlib.Path, value, mode: int = 0o600) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_suffix(path.suffix + ".tmp")
    temporary.write_text(json.dumps(value, ensure_ascii=False) + "\n", encoding="utf-8")
    temporary.chmod(mode)
    temporary.replace(path)


def bwrap_cmd(
    runtime: pathlib.Path,
    support: pathlib.Path,
    work_dir: pathlib.Path,
    *,
    network: bool = False,
    extra_env: dict[str, str] | None = None,
    host_args: list[str] | tuple[str, ...] = ("/input", "serve"),
) -> list[str]:
    bwrap = sandbox_binary()
    if not bwrap:
        raise RuntimeError("未安装 bubblewrap (bwrap)，请先通过系统包管理器安装")

    cmd = [bwrap]
    if not network:
        cmd.append("--unshare-net")
    cmd.extend([
        "--unshare-pid",
        "--die-with-parent",
        "--ro-bind", "/usr", "/usr",
        "--symlink", "usr/lib", "/lib",
        "--ro-bind-try", "/lib64", "/lib64",
        "--symlink", "usr/bin", "/bin",
        "--proc", "/proc",
        "--dev", "/dev",
        "--tmpfs", "/tmp",
        "--dir", "/etc",
        "--ro-bind-try", "/etc/localtime", "/etc/localtime",
    ])
    if network:
        cmd.extend([
            "--ro-bind", "/etc/resolv.conf", "/etc/resolv.conf",
            "--ro-bind", "/etc/hosts", "/etc/hosts",
            "--ro-bind", "/etc/nsswitch.conf", "/etc/nsswitch.conf",
            "--ro-bind-try", "/etc/ssl", "/etc/ssl",
            "--ro-bind-try", "/etc/pki", "/etc/pki",
            "--ro-bind-try", "/etc/ca-certificates", "/etc/ca-certificates",
        ])
    cmd.extend([
        "--ro-bind", str(runtime), "/input",
        "--ro-bind", str(support), "/support",
        "--bind", str(work_dir), "/work",
        "--chdir", "/work",
        "--setenv", "PATH", "/usr/bin",
        "--setenv", "HOME", "/work",
        "--setenv", "WETYPE_SUPPORT_DIR", "/support",
    ])
    for key, value in (extra_env or {}).items():
        cmd.extend(["--setenv", key, str(value)])
    cmd.append("/support/wetypex-engine-host")
    cmd.extend(host_args)
    return cmd
