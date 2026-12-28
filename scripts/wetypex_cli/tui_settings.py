"""Settings tab for the WeTypeX curses TUI."""
from __future__ import annotations

import curses
from typing import Any

from . import config, ui
from . import tui_core as core


class SettingsTab:
    key = "settings"
    label = "1 设置"
    hint = "Tab/1-4 切页  ↑↓/jk 移动  Space/←→ 调整  s 保存  d 默认  r 重载  q 退出"

    def __init__(self, app) -> None:
        self.app = app
        self.values: dict[str, Any] = config.load_config()
        self.saved: dict[str, Any] = dict(self.values)
        self.active_frontend: str | None = None
        self.visible_specs: list[config.OptionSpec] = []
        self.rows: list[tuple[str, Any]] = []
        self.cursor = 0
        self.scroll = 0
        self._rebuild_rows()

    def _rebuild_rows(self) -> None:
        prev_key = None
        if 0 <= self.cursor < len(self.rows):
            kind, payload = self.rows[self.cursor]
            if kind == "spec":
                prev_key = payload.key
        self.active_frontend = config.detect_active_frontend()
        self.visible_specs = [
            spec
            for spec in config.CONFIG_SPECS
            if spec.frontend is None
            or self.active_frontend is None
            or spec.frontend == self.active_frontend
        ]
        self.rows = []
        last_group = None
        for spec in self.visible_specs:
            if spec.group != last_group:
                self.rows.append(("group", spec.group))
                last_group = spec.group
            self.rows.append(("spec", spec))
        if prev_key is not None:
            matched = next(
                (i for i, (kind, payload) in enumerate(self.rows) if kind == "spec" and payload.key == prev_key),
                None,
            )
            if matched is not None:
                self.cursor = matched
                return
        self.cursor = next((i for i, (kind, _) in enumerate(self.rows) if kind == "spec"), 0)

    def is_dirty(self) -> bool:
        return any(
            self.values.get(spec.key) != self.saved.get(spec.key)
            for spec in self.visible_specs
        )

    def on_enter(self) -> None:
        pass

    def reload(self) -> None:
        self.values = config.load_config()
        self.saved = dict(self.values)
        self._rebuild_rows()
        self.app.set_status("已从磁盘重新加载 config.json", "ok")

    def render(self, top: int, body_h: int, width: int) -> None:
        stdscr = self.app.stdscr
        use_color = self.app.use_color
        total = len(self.rows)
        self.scroll = core.scroll_window(self.cursor, self.scroll, body_h, total)
        label_col = min(24, max(16, width // 3))
        val_col = min(24, max(14, width // 3))
        for offset in range(body_h):
            idx = self.scroll + offset
            if idx >= total:
                break
            kind, payload = self.rows[idx]
            y = top + offset
            if kind == "group":
                core.safe_addstr(
                    stdscr,
                    y,
                    1,
                    f"── {payload} ──",
                    core.attr(use_color, core.COLOR_GROUP, curses.A_BOLD),
                )
                continue
            spec: config.OptionSpec = payload
            val = self.values[spec.key]
            changed = val != self.saved.get(spec.key)
            marker = "*" if changed else " "
            val_text = config.format_option_value(spec, val)
            if spec.kind == "bool":
                val_text = f"[{'x' if val else ' '}] {val_text}"
            elif spec.kind == "int":
                val_text = f"< {val} >"
            elif spec.kind == "enum":
                val_text = f"< {val_text} >"
            label = config.spec_display_label(
                spec, include_frontend=(self.active_frontend is None)
            )
            line = (
                f" {marker} {ui.pad_right(label, label_col)}"
                f"  {ui.pad_right(val_text, val_col)}"
            )
            if spec.description and width > label_col + val_col + 14:
                line += f"  {spec.description}"
            is_sel = idx == self.cursor
            if is_sel:
                row_attr = core.attr(use_color, core.COLOR_SELECTED, curses.A_BOLD)
            elif changed:
                row_attr = core.attr(use_color, core.COLOR_WARN)
            elif spec.kind == "bool" and val:
                row_attr = core.attr(use_color, core.COLOR_OK)
            else:
                row_attr = core.attr(use_color, core.COLOR_NORMAL)
            core.safe_addstr(stdscr, y, 0, line, row_attr, fill=is_sel)

    def _adjust_setting(self, spec: config.OptionSpec, direction: int, activate: bool = False) -> None:
        current = self.values[spec.key]
        if spec.kind == "bool":
            self.values[spec.key] = not bool(current)
            self.app.set_status(f"已修改 {spec.key}（尚未保存，按 s 保存）", "info")
        elif spec.kind == "int":
            lo = spec.min_value if spec.min_value is not None else 0
            hi = spec.max_value if spec.max_value is not None else 99
            if activate:
                nxt = current + 1
                self.values[spec.key] = lo if nxt > hi else nxt
            else:
                self.values[spec.key] = max(lo, min(hi, int(current) + direction))
            self.app.set_status(f"已修改 {spec.key} = {self.values[spec.key]}（按 s 保存）", "info")
        elif spec.kind == "enum":
            keys = [k for k, _ in spec.choices]
            idx = keys.index(current) if current in keys else 0
            step = 1 if (activate or direction >= 0) else -1
            self.values[spec.key] = keys[(idx + step) % len(keys)]
            self.app.set_status(
                f"已修改 {spec.key} = {config.format_option_value(spec, self.values[spec.key])}（按 s 保存）",
                "info",
            )
        elif spec.kind == "str" and activate:
            def _edit() -> str | None:
                print(f"\n编辑 {spec.label} ({spec.key})")
                if spec.description:
                    print(f"说明: {spec.description}")
                print("直接回车保持原值，输入 - 清空。")
                return core.prompt_line("新值", str(current))

            entered = core.suspend_curses(self.app.stdscr, _edit)
            if entered is None:
                self.app.set_status("已取消编辑", "info")
            elif entered == "-":
                self.values[spec.key] = ""
                self.app.set_status(f"已清空 {spec.key}（按 s 保存）", "info")
            elif entered != "":
                self.values[spec.key] = entered.strip()
                self.app.set_status(f"已修改 {spec.key}（按 s 保存）", "info")

    def handle_key(self, ch: int, body_h: int) -> None:
        if ch in (curses.KEY_UP, ord("k")):
            self.cursor = core.move_selectable(self.rows, self.cursor, -1, {"spec"})
        elif ch in (curses.KEY_DOWN, ord("j")):
            self.cursor = core.move_selectable(self.rows, self.cursor, 1, {"spec"})
        elif ch == curses.KEY_PPAGE:
            self.cursor = core.move_selectable(self.rows, self.cursor, -max(1, body_h - 1), {"spec"})
        elif ch == curses.KEY_NPAGE:
            self.cursor = core.move_selectable(self.rows, self.cursor, max(1, body_h - 1), {"spec"})
        elif ch in (ord(" "), ord("\n"), ord("\r"), curses.KEY_ENTER):
            kind, payload = self.rows[self.cursor]
            if kind == "spec":
                self._adjust_setting(payload, 1, activate=True)
        elif ch in (curses.KEY_LEFT, ord("h")):
            kind, payload = self.rows[self.cursor]
            if kind == "spec":
                self._adjust_setting(payload, -1, activate=False)
        elif ch in (curses.KEY_RIGHT, ord("l")):
            kind, payload = self.rows[self.cursor]
            if kind == "spec":
                self._adjust_setting(payload, 1, activate=False)
        elif ch == ord("d"):
            kind, payload = self.rows[self.cursor]
            if kind == "spec":
                self.values[payload.key] = payload.default
                self.app.set_status(f"已将 {payload.key} 恢复为默认值（按 s 保存）", "info")
        elif ch == ord("s"):
            try:
                payload = {spec.key: self.values[spec.key] for spec in self.visible_specs}
                notified = config.save_config(payload, notify=True)
                self.saved.update(payload)
                msg = "配置已保存"
                if notified:
                    msg += "，已通知 Fcitx5 重载"
                elif self.active_frontend == "ibus":
                    msg += "（IBus 将自动重载）"
                self.app.set_status(msg, "ok")
            except (OSError, ValueError) as error:
                self.app.set_status(f"保存失败: {error}", "err")
        elif ch == ord("r"):
            self.reload()
