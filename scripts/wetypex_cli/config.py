"""Shared config.json schema, load/save helpers, and reload notification."""
from dataclasses import dataclass
import os
import pathlib
import shutil
import subprocess
from typing import Any

from . import paths


@dataclass(frozen=True)
class OptionSpec:
    key: str
    label: str
    group: str
    kind: str  # "bool" | "int" | "enum" | "str"
    default: Any
    choices: tuple[tuple[str, str], ...] = ()
    min_value: int | None = None
    max_value: int | None = None
    description: str = ""


CONFIG_SPECS: tuple[OptionSpec, ...] = (
    # 基本输入
    OptionSpec("smart_input", "智能拼写", "基本输入", "bool", True, description="原版邻键/交换/增漏字纠错"),
    OptionSpec("chinese_punctuation", "中文标点", "基本输入", "bool", True, description="中文模式默认使用中文标点"),
    OptionSpec(
        "default_language",
        "默认输入语言",
        "基本输入",
        "enum",
        "chinese",
        choices=(("chinese", "中文"), ("english", "英文")),
        description="新输入框初始语言",
    ),
    OptionSpec("cloud_candidates", "输入时云候选", "基本输入", "bool", True, description="联网且非单机时启用云候选"),
    OptionSpec("standalone", "单机模式", "基本输入", "bool", False, description="无网络沙箱运行并停止 syncd"),
    OptionSpec("password_protection", "密码框保护", "基本输入", "bool", True, description="密码输入框中禁用输入法"),
    # 表情与推荐
    OptionSpec("emoji_recommend", "表情和颜文字推荐", "表情与推荐", "bool", True, description="推荐总开关"),
    OptionSpec("normal_emoji", "Emoji 推荐", "表情与推荐", "bool", True, description="普通 Emoji 候选"),
    OptionSpec("kaomoji", "颜文字推荐", "表情与推荐", "bool", True, description="颜文字候选"),
    OptionSpec("symbol_emoji", "符号表情推荐", "表情与推荐", "bool", True, description="符号表情候选"),
    # 外观
    OptionSpec("page_size", "每页候选数", "外观", "int", 5, min_value=3, max_value=9, description="候选窗每页显示数量 (3–9)"),
    OptionSpec("vertical", "候选词竖排", "外观", "bool", False, description="竖排显示候选词列表"),
    OptionSpec(
        "preedit_position",
        "拼音显示位置",
        "外观",
        "enum",
        "client",
        choices=(("client", "输入框内"), ("candidate", "候选框内")),
        description="组合拼音显示位置",
    ),
    # 快捷键
    OptionSpec("language_switch_keys", "中英文切换按键", "快捷键", "str", "Shift_L Shift_R", description="空格分隔的按键名列表"),
    OptionSpec("half_full_switch", "全半角切换开关", "快捷键", "bool", False, description="启用全半角切换快捷键"),
    OptionSpec("half_full_keys", "全半角切换按键", "快捷键", "str", "Shift+space", description="空格分隔的按键名列表"),
    OptionSpec("traditional_switch", "简繁体切换开关", "快捷键", "bool", False, description="启用简繁体切换快捷键"),
    OptionSpec("traditional_switch_keys", "简繁体切换按键", "快捷键", "str", "Control+Shift+F", description="空格分隔的按键名列表"),
    # 模糊拼音（19 组）
    OptionSpec("fuzzy_nl", "模糊音 n / l", "模糊拼音（19 组）", "bool", False),
    OptionSpec("fuzzy_rl", "模糊音 r / l", "模糊拼音（19 组）", "bool", False),
    OptionSpec("fuzzy_hf", "模糊音 h / f", "模糊拼音（19 组）", "bool", False),
    OptionSpec("fuzzy_gk", "模糊音 g / k", "模糊拼音（19 组）", "bool", False),
    OptionSpec("fuzzy_an_ang", "模糊音 an / ang", "模糊拼音（19 组）", "bool", False),
    OptionSpec("fuzzy_ian_iang", "模糊音 ian / iang", "模糊拼音（19 组）", "bool", False),
    OptionSpec("fuzzy_uan_uang", "模糊音 uan / uang", "模糊拼音（19 组）", "bool", False),
    OptionSpec("fuzzy_c_ch", "模糊音 c / ch", "模糊拼音（19 组）", "bool", False),
    OptionSpec("fuzzy_s_sh", "模糊音 s / sh", "模糊拼音（19 组）", "bool", False),
    OptionSpec("fuzzy_z_zh", "模糊音 z / zh", "模糊拼音（19 组）", "bool", False),
    OptionSpec("fuzzy_hui_fei", "模糊音 hui / fei", "模糊拼音（19 组）", "bool", False),
    OptionSpec("fuzzy_en_eng", "模糊音 en / eng", "模糊拼音（19 组）", "bool", False),
    OptionSpec("fuzzy_in_ing", "模糊音 in / ing", "模糊拼音（19 组）", "bool", False),
    OptionSpec("fuzzy_on_ong", "模糊音 on / ong", "模糊拼音（19 组）", "bool", False),
    OptionSpec("fuzzy_huang_wang", "模糊音 huang / wang", "模糊拼音（19 组）", "bool", False),
    OptionSpec("fuzzy_un_ong", "模糊音 un / ong", "模糊拼音（19 组）", "bool", False),
    OptionSpec("fuzzy_un_iong", "模糊音 un / iong", "模糊拼音（19 组）", "bool", False),
    OptionSpec("fuzzy_an_ai", "模糊音 an / ai", "模糊拼音（19 组）", "bool", False),
    OptionSpec("fuzzy_eng_ong", "模糊音 eng / ong", "模糊拼音（19 组）", "bool", False),
)

SPECS_BY_KEY: dict[str, OptionSpec] = {spec.key: spec for spec in CONFIG_SPECS}


def get_spec(key: str) -> OptionSpec:
    spec = SPECS_BY_KEY.get(key)
    if not spec:
        raise ValueError(f"未知配置项: {key}（可用 'wetypex config list' 查看全部键名）")
    return spec


def _normalize_value(spec: OptionSpec, raw: Any) -> Any:
    if spec.kind == "bool":
        return bool(raw)
    if spec.kind == "int":
        try:
            value = int(raw)
        except (TypeError, ValueError):
            value = int(spec.default)
        if spec.min_value is not None:
            value = max(spec.min_value, value)
        if spec.max_value is not None:
            value = min(spec.max_value, value)
        return value
    if spec.kind == "enum":
        valid = {choice_key for choice_key, _ in spec.choices}
        text = str(raw) if isinstance(raw, str) else spec.default
        return text if text in valid else spec.default
    return raw if isinstance(raw, str) else spec.default


def load_config() -> dict[str, Any]:
    raw = paths.read_json(paths.config_path(), {})
    data = raw if isinstance(raw, dict) else {}
    merged = dict(data)
    for spec in CONFIG_SPECS:
        if spec.key in data:
            merged[spec.key] = _normalize_value(spec, data[spec.key])
        else:
            merged[spec.key] = spec.default
    return merged


def _process_running(name: str) -> bool:
    """Check whether the current user has a live process named *name*."""
    uid = os.getuid()
    try:
        entries = list(pathlib.Path("/proc").iterdir())
    except OSError:
        return False
    for entry in entries:
        if not entry.name.isdigit():
            continue
        try:
            if entry.stat().st_uid != uid:
                continue
            status = (entry / "status").read_text(encoding="utf-8", errors="ignore")
        except OSError:
            continue
        comm = ""
        state = ""
        for line in status.splitlines():
            if line.startswith("Name:"):
                comm = line.split(":", 1)[1].strip()
            elif line.startswith("State:"):
                state = line.split(":", 1)[1].strip()
        if comm == name and not state.startswith("Z"):
            return True
    return False


def notify_reload() -> bool:
    # Never invoke fcitx5-remote when Fcitx5 is not running: it can D-Bus
    # activate Fcitx5 and steal the input method from an active IBus session.
    if not _process_running("fcitx5"):
        return False
    remote = shutil.which("fcitx5-remote")
    if not remote:
        return False
    try:
        result = subprocess.run(
            [remote, "-r"],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            timeout=2,
            check=False,
        )
        return result.returncode == 0
    except (OSError, subprocess.SubprocessError):
        return False


def save_config(values: dict[str, Any], *, notify: bool = True) -> bool:
    raw = paths.read_json(paths.config_path(), {})
    merged = dict(raw) if isinstance(raw, dict) else {}
    for key, value in values.items():
        spec = SPECS_BY_KEY.get(key)
        merged[key] = _normalize_value(spec, value) if spec else value
    paths.write_json_atomic(paths.config_path(), merged, mode=0o600)
    return notify_reload() if notify else False


def parse_option_value(spec: OptionSpec, raw: str) -> Any:
    text = raw.strip()
    if spec.kind == "bool":
        lowered = text.lower()
        if lowered in ("true", "1", "on", "yes", "开启", "启用", "开"):
            return True
        if lowered in ("false", "0", "off", "no", "关闭", "禁用", "关"):
            return False
        raise ValueError(f"{spec.key} 需要布尔值（true/false 或 on/off）")
    if spec.kind == "int":
        try:
            value = int(text)
        except ValueError as error:
            raise ValueError(f"{spec.key} 需要整数") from error
        if spec.min_value is not None and value < spec.min_value:
            raise ValueError(f"{spec.key} 不能小于 {spec.min_value}")
        if spec.max_value is not None and value > spec.max_value:
            raise ValueError(f"{spec.key} 不能大于 {spec.max_value}")
        return value
    if spec.kind == "enum":
        valid = {choice_key for choice_key, _ in spec.choices}
        if text not in valid:
            raise ValueError(f"{spec.key} 可选值为: {', '.join(k for k, _ in spec.choices)}")
        return text
    return raw


def format_option_value(spec: OptionSpec, value: Any) -> str:
    if spec.kind == "bool":
        return "开启" if value else "关闭"
    if spec.kind == "enum":
        for choice_key, label in spec.choices:
            if choice_key == value:
                return f"{label} ({choice_key})"
    return str(value)
