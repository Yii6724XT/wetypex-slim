"""Terminal formatting helpers with CJK display-width alignment and optional color."""
import datetime
import json
import os
import sys
import unicodedata


def _use_color() -> bool:
    if os.environ.get("NO_COLOR"):
        return False
    return sys.stdout.isatty()


def _style(text: str, code: str) -> str:
    if not _use_color():
        return text
    return f"\033[{code}m{text}\033[0m"


def bold(text: str) -> str:
    return _style(text, "1")


def dim(text: str) -> str:
    return _style(text, "2")


def ok_text(text: str) -> str:
    return _style(text, "32")


def warn_text(text: str) -> str:
    return _style(text, "33")


def err_text(text: str) -> str:
    return _style(text, "31")


def display_width(text: str) -> int:
    width = 0
    for ch in text:
        width += 2 if unicodedata.east_asian_width(ch) in ("W", "F") else 1
    return width


def pad_right(text: str, target_width: int) -> str:
    extra = target_width - display_width(text)
    return text + (" " * extra if extra > 0 else "")


def truncate_width(text: str, max_width: int, ellipsis: str = "…") -> str:
    if max_width <= 0:
        return ""
    if display_width(text) <= max_width:
        return text
    ellipsis_w = display_width(ellipsis)
    if max_width <= ellipsis_w:
        out = []
        used = 0
        for ch in text:
            w = 2 if unicodedata.east_asian_width(ch) in ("W", "F") else 1
            if used + w > max_width:
                break
            out.append(ch)
            used += w
        return "".join(out)
    limit = max_width - ellipsis_w
    out = []
    used = 0
    for ch in text:
        w = 2 if unicodedata.east_asian_width(ch) in ("W", "F") else 1
        if used + w > limit:
            break
        out.append(ch)
        used += w
    return "".join(out) + ellipsis


def print_section(title: str) -> None:
    print(bold(title))


def print_kv(rows: list[tuple[str, str]], *, indent: str = "  ") -> None:
    if not rows:
        return
    key_width = max(display_width(label) for label, _ in rows)
    for label, value in rows:
        print(f"{indent}{pad_right(label, key_width)} : {value}")


def print_table(headers: list[str], rows: list[list[str]], *, indent: str = "  ") -> None:
    widths = [display_width(h) for h in headers]
    for row in rows:
        for i, cell in enumerate(row):
            widths[i] = max(widths[i], display_width(cell))
    header_line = "  ".join(pad_right(h, widths[i]) for i, h in enumerate(headers))
    sep_line = "  ".join("-" * widths[i] for i in range(len(headers)))
    print(f"{indent}{bold(header_line)}")
    print(f"{indent}{dim(sep_line)}")
    for row in rows:
        line = "  ".join(pad_right(cell, widths[i]) for i, cell in enumerate(row))
        print(f"{indent}{line}")


def print_json(data) -> None:
    print(json.dumps(data, ensure_ascii=False, indent=2))


def print_error(message: str) -> None:
    prefix = f"\033[31m错误:\033[0m " if (not os.environ.get("NO_COLOR") and sys.stderr.isatty()) else "错误: "
    print(f"{prefix}{message}", file=sys.stderr)


def format_bool(value: bool, yes: str = "已启用", no: str = "未启用") -> str:
    return ok_text(yes) if value else dim(no)


def sync_switch_rows(mask: int) -> list[tuple[str, str]]:
    return [
        ("跨设备剪贴板", format_bool(bool(mask & 1), "开启", "关闭")),
        ("常用语同步", format_bool(bool(mask & 2), "开启", "关闭")),
        ("个人词库同步", format_bool(bool(mask & 4), "开启", "关闭")),
    ]


def format_sync_switches_inline(mask: int) -> str:
    items = [
        ("剪贴板", bool(mask & 1)),
        ("常用语", bool(mask & 2)),
        ("词库", bool(mask & 4)),
    ]
    return "  ".join(f"{name}:{format_bool(enabled, '开启', '关闭')}" for name, enabled in items)


def format_platform(platform_id: int) -> str:
    return {
        1: "Android",
        2: "iOS",
        3: "Windows",
        4: "macOS",
        5: "macOS / Linux",
        6: "Windows",
    }.get(platform_id, f"未知 ({platform_id})")


def format_timestamp(value: int) -> str:
    if not value:
        return "-"
    if value > 10_000_000_000:
        value = value // 1000
    try:
        return datetime.datetime.fromtimestamp(value).strftime("%Y-%m-%d %H:%M")
    except (OSError, OverflowError, ValueError):
        return str(value)
