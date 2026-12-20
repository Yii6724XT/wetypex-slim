"""Standard-library curses TUI for WeTypeX settings, hotwords, account, and status."""
from __future__ import annotations

import curses
import locale
import os
import pathlib
import sys
import time
from typing import Any, Callable

from . import account, config, ipc, paths, runtime, ui

TABS: tuple[tuple[str, str], ...] = (
    ("settings", "1 设置"),
    ("hotwords", "2 常用语"),
    ("account", "3 账户同步"),
    ("status", "4 状态与运行时"),
)

_SYNC_SWITCHES: tuple[tuple[int, str], ...] = (
    (1, "跨设备剪贴板"),
    (2, "常用语同步"),
    (4, "个人词库同步"),
)

_COLOR_NORMAL = 0
_COLOR_HEADER = 1
_COLOR_TAB_ACTIVE = 2
_COLOR_SELECTED = 3
_COLOR_GROUP = 4
_COLOR_OK = 5
_COLOR_WARN = 6
_COLOR_ERR = 7
_COLOR_DIM = 8


def _init_colors() -> bool:
    if not curses.has_colors():
        return False
    try:
        curses.start_color()
        curses.use_default_colors()
        curses.init_pair(_COLOR_HEADER, curses.COLOR_BLACK, curses.COLOR_CYAN)
        curses.init_pair(_COLOR_TAB_ACTIVE, curses.COLOR_BLACK, curses.COLOR_GREEN)
        curses.init_pair(_COLOR_SELECTED, curses.COLOR_BLACK, curses.COLOR_WHITE)
        curses.init_pair(_COLOR_GROUP, curses.COLOR_CYAN, -1)
        curses.init_pair(_COLOR_OK, curses.COLOR_GREEN, -1)
        curses.init_pair(_COLOR_WARN, curses.COLOR_YELLOW, -1)
        curses.init_pair(_COLOR_ERR, curses.COLOR_RED, -1)
        curses.init_pair(_COLOR_DIM, curses.COLOR_WHITE, -1)
        return True
    except curses.error:
        return False


def _attr(use_color: bool, pair: int, extra: int = 0) -> int:
    if not use_color:
        if pair == _COLOR_SELECTED:
            return curses.A_REVERSE | extra
        if pair in (_COLOR_HEADER, _COLOR_TAB_ACTIVE):
            return curses.A_REVERSE | curses.A_BOLD | extra
        if pair == _COLOR_GROUP:
            return curses.A_BOLD | extra
        if pair == _COLOR_DIM:
            return curses.A_DIM | extra
        return extra
    if pair == _COLOR_DIM:
        return curses.color_pair(pair) | curses.A_DIM | extra
    return curses.color_pair(pair) | extra


def _safe_addstr(stdscr, y: int, x: int, text: str, attr: int = 0, *, fill: bool = False) -> None:
    height, width = stdscr.getmaxyx()
    if y < 0 or y >= height or x < 0 or x >= width:
        return
    # Leave 1 column on the bottom-right corner to avoid curses ERR on scroll.
    max_w = width - x - (1 if y == height - 1 else 0)
    if max_w <= 0:
        return
    rendered = ui.truncate_width(text, max_w)
    if fill:
        rendered = ui.pad_right(rendered, max_w)
    try:
        stdscr.addstr(y, x, rendered, attr)
    except curses.error:
        pass


def _suspend_curses(stdscr, fn: Callable[[], Any]) -> Any:
    curses.def_prog_mode()
    curses.endwin()
    try:
        return fn()
    finally:
        curses.reset_prog_mode()
        stdscr.clear()
        stdscr.refresh()


def _pause_return() -> None:
    try:
        input("\n按回车键返回 TUI...")
    except (EOFError, KeyboardInterrupt):
        pass


def _prompt_line(prompt: str, default: str = "") -> str | None:
    suffix = f" [当前: {default}]" if default else ""
    try:
        value = input(f"{prompt}{suffix}: ")
        return value
    except (EOFError, KeyboardInterrupt):
        return None


def _confirm_in_bar(stdscr, use_color: bool, message: str) -> bool:
    height, _ = stdscr.getmaxyx()
    _safe_addstr(
        stdscr,
        max(0, height - 2),
        0,
        f" {message} (y/N)",
        _attr(use_color, _COLOR_WARN, curses.A_BOLD),
        fill=True,
    )
    stdscr.refresh()
    ch = stdscr.getch()
    return ch in (ord("y"), ord("Y"))


def _scroll_window(cursor_row: int, scroll: int, visible_rows: int, total_rows: int) -> int:
    if visible_rows <= 0 or total_rows <= visible_rows:
        return 0
    if cursor_row < scroll:
        scroll = cursor_row
    elif cursor_row >= scroll + visible_rows:
        scroll = cursor_row - visible_rows + 1
    return max(0, min(scroll, total_rows - visible_rows))


class _WeTypeXTui:
    def __init__(self, stdscr, initial_tab: str = "settings") -> None:
        self.stdscr = stdscr
        self.use_color = _init_colors()
        self.tab_index = next(
            (i for i, (key, _) in enumerate(TABS) if key == initial_tab),
            0,
        )
        self.status_msg = "就绪"
        self.status_kind = "info"  # "info" | "ok" | "warn" | "err"
        self.confirm_quit = False

        # Settings tab state
        self.settings_values: dict[str, Any] = config.load_config()
        self.settings_saved: dict[str, Any] = dict(self.settings_values)
        self.settings_rows: list[tuple[str, Any]] = []
        last_group = None
        for spec in config.CONFIG_SPECS:
            if spec.group != last_group:
                self.settings_rows.append(("group", spec.group))
                last_group = spec.group
            self.settings_rows.append(("spec", spec))
        self.settings_cursor = next(
            i for i, (kind, _) in enumerate(self.settings_rows) if kind == "spec"
        )
        self.settings_scroll = 0

        # Hotwords tab state
        self.hotwords_loaded = False
        self.hotwords: list[dict] = []
        self.hotwords_error = ""
        self.hotwords_cursor = 0
        self.hotwords_scroll = 0

        # Account tab state
        self.account_info: dict = {}
        self.account_online = False
        self.account_error = ""
        self.account_rows: list[tuple[str, Any]] = []
        self.account_cursor = 0
        self.account_scroll = 0
        self._load_account_cache()

        # Status/runtime tab state
        self.status_data: dict = {}
        self.status_loaded = False
        self.status_cursor = 0
        self.status_scroll = 0

    def _set_status(self, message: str, kind: str = "info") -> None:
        self.status_msg = message
        self.status_kind = kind

    def _settings_dirty(self) -> bool:
        return any(
            self.settings_values.get(spec.key) != self.settings_saved.get(spec.key)
            for spec in config.CONFIG_SPECS
        )

    # ---------- Data loaders ----------

    def _reload_settings(self) -> None:
        self.settings_values = config.load_config()
        self.settings_saved = dict(self.settings_values)
        self._set_status("已从磁盘重新加载 config.json", "ok")

    def _load_hotwords(self) -> None:
        self.hotwords_loaded = True
        try:
            self.hotwords = ipc.hotword_list()
            self.hotwords_error = ""
            if self.hotwords:
                self.hotwords_cursor = min(self.hotwords_cursor, len(self.hotwords) - 1)
            else:
                self.hotwords_cursor = 0
            self._set_status(f"已加载 {len(self.hotwords)} 条本地常用语", "ok")
        except (OSError, ValueError, RuntimeError) as error:
            self.hotwords = []
            self.hotwords_error = str(error)
            self._set_status(f"加载常用语失败: {error}", "err")

    def _rebuild_account_rows(self) -> None:
        rows: list[tuple[str, Any]] = []
        info = self.account_info
        group_id = int(info.get("group_id", 0) or 0)
        func_switch = int(info.get("func_switch", 0) or 0)
        self_uin = int(info.get("self_uin", 0) or 0)

        rows.append(("group", "同步开关"))
        for bit, label in _SYNC_SWITCHES:
            rows.append(("switch", (bit, label, bool(func_switch & bit), group_id)))

        devices = list(info.get("devices") or [])
        if devices:
            rows.append(("group", f"已绑定设备（{len(devices)} 台）"))
            for dev in devices:
                rows.append(("device", (dev, self_uin)))

        self.account_rows = rows
        selectable = [i for i, (kind, _) in enumerate(rows) if kind in ("switch", "device")]
        if selectable:
            if self.account_cursor not in selectable:
                self.account_cursor = selectable[0]
        else:
            self.account_cursor = 0

    def _load_account_cache(self) -> None:
        identity = paths.read_json(paths.account_dir() / "identity.json", {})
        sync_state = paths.read_json(paths.state_dir() / "sync-state.json", {})
        if not isinstance(identity, dict):
            identity = {}
        if not isinstance(sync_state, dict):
            sync_state = {}
        self.account_info = {
            "has_identity": bool(identity.get("uin")),
            "self_uin": int(identity.get("uin", 0) or 0),
            "group_id": int(sync_state.get("group_id", 0) or 0),
            "func_switch": int(sync_state.get("func_switch", 0) or 0),
            "devices": [],
        }
        self.account_online = False
        self.account_error = ""
        self._rebuild_account_rows()

    def _refresh_account_online(self) -> None:
        self._set_status("正在联网查询设备组状态...", "info")
        self._render()
        try:
            info = account.group_info(0)
            if not info.get("ok"):
                self.account_error = (
                    f"获取设备组失败 (传输错误 {info.get('error')}，服务错误 {info.get('service_error')})"
                )
                self._set_status(self.account_error, "err")
                return
            self.account_info = {**info, "has_identity": True}
            self.account_online = True
            self.account_error = ""
            self._rebuild_account_rows()
            self._set_status("已刷新在线设备组状态", "ok")
        except (OSError, ValueError, RuntimeError) as error:
            self.account_error = str(error)
            self._set_status(f"查询失败: {error}", "err")

    def _load_status(self) -> None:
        self.status_loaded = True
        rt = runtime.inspect_runtime()
        alive = ipc.backend_alive()
        cfg = paths.read_json(paths.config_path(), {})
        standalone = bool(cfg.get("standalone", False)) if isinstance(cfg, dict) else False
        net_error = ""
        net_info = None
        try:
            net_info = account.network_info()
        except (OSError, ValueError, RuntimeError) as error:
            net_error = str(error)
        self.status_data = {
            "runtime": rt,
            "backend_alive": alive,
            "standalone": standalone,
            "network": net_info,
            "network_error": net_error,
        }
        self._set_status("状态信息已刷新", "ok")

    def _on_enter_tab(self) -> None:
        tab_key = TABS[self.tab_index][0]
        if tab_key == "hotwords" and not self.hotwords_loaded:
            self._load_hotwords()
        elif tab_key == "status" and not self.status_loaded:
            self._load_status()

    # ---------- Helpers for list cursor movement ----------

    @staticmethod
    def _move_selectable(rows: list[tuple[str, Any]], current: int, delta: int, kinds: set[str]) -> int:
        selectable = [i for i, (kind, _) in enumerate(rows) if kind in kinds]
        if not selectable:
            return current
        if current not in selectable:
            return selectable[0]
        pos = selectable.index(current)
        new_pos = max(0, min(len(selectable) - 1, pos + delta))
        return selectable[new_pos]

    # ---------- Rendering ----------

    def _render_chrome(self) -> tuple[int, int]:
        height, width = self.stdscr.getmaxyx()
        dirty = "*" if self._settings_dirty() else ""
        title = f" WeTypeX 管理面板{dirty}  (q 退出)"
        _safe_addstr(
            self.stdscr,
            0,
            0,
            title,
            _attr(self.use_color, _COLOR_HEADER, curses.A_BOLD),
            fill=True,
        )

        # Tab bar
        x = 1
        _safe_addstr(self.stdscr, 1, 0, " " * max(0, width), _attr(self.use_color, _COLOR_NORMAL))
        for i, (_, label) in enumerate(TABS):
            text = f" [{label}] "
            pair = _COLOR_TAB_ACTIVE if i == self.tab_index else _COLOR_NORMAL
            extra = curses.A_BOLD if i == self.tab_index else 0
            _safe_addstr(self.stdscr, 1, x, text, _attr(self.use_color, pair, extra))
            x += ui.display_width(text) + 1

        _safe_addstr(
            self.stdscr,
            2,
            0,
            "─" * max(0, width),
            _attr(self.use_color, _COLOR_DIM),
        )

        # Status + hint footer
        kind_pair = {
            "ok": _COLOR_OK,
            "warn": _COLOR_WARN,
            "err": _COLOR_ERR,
        }.get(self.status_kind, _COLOR_NORMAL)
        if height >= 4:
            _safe_addstr(
                self.stdscr,
                height - 2,
                0,
                f" {self.status_msg}",
                _attr(self.use_color, kind_pair),
                fill=True,
            )
        hints = {
            "settings": "Tab/1-4 切页  ↑↓/jk 移动  Space/←→ 调整  s 保存  d 默认  r 重载  q 退出",
            "hotwords": "Tab/1-4 切页  ↑↓/jk 移动  a 新增  e/Enter 编辑  d 删除  r 刷新  q 退出",
            "account": "Tab/1-4 切页  ↑↓/jk 移动  Space 开关  o 联网刷新  s 同步  c 发文本  p 配对  u 解绑  q 退出",
            "status": "Tab/1-4 切页  r 刷新  c 自检核心/网络  i 下载安装运行时  a 本地ZIP安装  q 退出",
        }
        if height >= 2:
            _safe_addstr(
                self.stdscr,
                height - 1,
                0,
                f" {hints[TABS[self.tab_index][0]]}",
                _attr(self.use_color, _COLOR_DIM),
                fill=True,
            )
        body_top = 3
        body_height = max(0, height - 5)
        return body_top, body_height

    def _render_settings(self, top: int, body_h: int, width: int) -> None:
        total = len(self.settings_rows)
        self.settings_scroll = _scroll_window(self.settings_cursor, self.settings_scroll, body_h, total)
        label_col = min(24, max(16, width // 3))
        val_col = min(24, max(14, width // 3))
        for offset in range(body_h):
            idx = self.settings_scroll + offset
            if idx >= total:
                break
            kind, payload = self.settings_rows[idx]
            y = top + offset
            if kind == "group":
                _safe_addstr(
                    self.stdscr,
                    y,
                    1,
                    f"── {payload} ──",
                    _attr(self.use_color, _COLOR_GROUP, curses.A_BOLD),
                )
                continue
            spec: config.OptionSpec = payload
            val = self.settings_values[spec.key]
            changed = val != self.settings_saved.get(spec.key)
            marker = "*" if changed else " "
            val_text = config.format_option_value(spec, val)
            if spec.kind == "bool":
                val_text = f"[{'x' if val else ' '}] {val_text}"
            elif spec.kind == "int":
                val_text = f"< {val} >"
            elif spec.kind == "enum":
                val_text = f"< {val_text} >"
            line = (
                f" {marker} {ui.pad_right(spec.label, label_col)}"
                f"  {ui.pad_right(val_text, val_col)}"
            )
            if spec.description and width > label_col + val_col + 14:
                line += f"  {spec.description}"
            is_sel = idx == self.settings_cursor
            if is_sel:
                attr = _attr(self.use_color, _COLOR_SELECTED, curses.A_BOLD)
            elif changed:
                attr = _attr(self.use_color, _COLOR_WARN)
            elif spec.kind == "bool" and val:
                attr = _attr(self.use_color, _COLOR_OK)
            else:
                attr = _attr(self.use_color, _COLOR_NORMAL)
            _safe_addstr(self.stdscr, y, 0, line, attr, fill=is_sel)

    def _render_hotwords(self, top: int, body_h: int, width: int) -> None:
        if self.hotwords_error:
            _safe_addstr(
                self.stdscr,
                top + 1,
                2,
                f"无法读取常用语：{self.hotwords_error}",
                _attr(self.use_color, _COLOR_ERR),
            )
            _safe_addstr(
                self.stdscr,
                top + 3,
                2,
                "请先启用 WeTypeX 输入法并确保后端正在运行，然后按 r 重试。",
                _attr(self.use_color, _COLOR_DIM),
            )
            return
        if not self.hotwords:
            _safe_addstr(
                self.stdscr,
                top + 1,
                2,
                "（暂无本地常用语，按 a 新增）",
                _attr(self.use_color, _COLOR_DIM),
            )
            return
        header = f"  {ui.pad_right('输入码', 16)}  {ui.pad_right('内容', max(12, width - 38))}  ID"
        _safe_addstr(self.stdscr, top, 0, header, _attr(self.use_color, _COLOR_GROUP, curses.A_BOLD))
        list_top = top + 1
        list_h = max(0, body_h - 1)
        total = len(self.hotwords)
        self.hotwords_scroll = _scroll_window(self.hotwords_cursor, self.hotwords_scroll, list_h, total)
        content_w = max(12, width - 38)
        for offset in range(list_h):
            idx = self.hotwords_scroll + offset
            if idx >= total:
                break
            item = self.hotwords[idx]
            key = str(item.get("key", ""))
            words = str(item.get("words", "")).replace("\n", "\\n")
            wid = str(item.get("id", ""))
            line = f"  {ui.pad_right(ui.truncate_width(key, 16), 16)}  {ui.pad_right(ui.truncate_width(words, content_w), content_w)}  {wid}"
            is_sel = idx == self.hotwords_cursor
            attr = _attr(self.use_color, _COLOR_SELECTED, curses.A_BOLD) if is_sel else _attr(self.use_color, _COLOR_NORMAL)
            _safe_addstr(self.stdscr, list_top + offset, 0, line, attr, fill=is_sel)

    def _render_account(self, top: int, body_h: int, width: int) -> None:
        info = self.account_info
        group_id = int(info.get("group_id", 0) or 0)
        self_uin = int(info.get("self_uin", 0) or 0)
        has_id = bool(info.get("has_identity"))
        source = "在线" if self.account_online else "本地缓存，按 o 联网刷新"
        summary = (
            f"配对状态: {'已关联设备组 ' + str(group_id) if group_id else ('已初始化身份，未配对' if has_id else '未初始化')}"
            f"  |  本机 UIN: {self_uin or '-'}  ({source})"
        )
        _safe_addstr(
            self.stdscr,
            top,
            1,
            summary,
            _attr(self.use_color, _COLOR_OK if group_id else _COLOR_WARN),
        )
        row_offset = 1
        if self.account_error:
            _safe_addstr(self.stdscr, top + 1, 1, f"错误: {self.account_error}", _attr(self.use_color, _COLOR_ERR))
            row_offset = 2

        list_top = top + row_offset
        list_h = max(0, body_h - row_offset)
        total = len(self.account_rows)
        self.account_scroll = _scroll_window(self.account_cursor, self.account_scroll, list_h, total)
        for offset in range(list_h):
            idx = self.account_scroll + offset
            if idx >= total:
                break
            kind, payload = self.account_rows[idx]
            y = list_top + offset
            if kind == "group":
                _safe_addstr(
                    self.stdscr,
                    y,
                    1,
                    f"── {payload} ──",
                    _attr(self.use_color, _COLOR_GROUP, curses.A_BOLD),
                )
                continue
            is_sel = idx == self.account_cursor
            if kind == "switch":
                _, label, enabled, _ = payload
                state_text = f"[{'x' if enabled else ' '}] {'开启' if enabled else '关闭'}"
                line = f"  {ui.pad_right(label, 20)}  {state_text}"
            else:
                dev, s_uin = payload
                uin = int(dev.get("uin", 0) or 0)
                name = str(dev.get("name", "-"))
                if s_uin and uin == s_uin:
                    name += " (本机)"
                platform = ui.format_platform(int(dev.get("platform", 0) or 0))
                version = str(dev.get("client_version", "-"))
                bound = ui.format_timestamp(int(dev.get("bind_time", 0) or 0))
                line = f"  {ui.pad_right(str(uin), 16)}  {ui.pad_right(name, 22)}  {ui.pad_right(platform, 14)}  {ui.pad_right(version, 12)}  {bound}"
            attr = _attr(self.use_color, _COLOR_SELECTED, curses.A_BOLD) if is_sel else _attr(self.use_color, _COLOR_NORMAL)
            _safe_addstr(self.stdscr, y, 0, line, attr, fill=is_sel)

    def _render_status(self, top: int, body_h: int, _width: int) -> None:
        if not self.status_loaded:
            _safe_addstr(self.stdscr, top + 1, 2, "正在读取状态...", _attr(self.use_color, _COLOR_DIM))
            return
        rt = self.status_data.get("runtime", {})
        alive = bool(self.status_data.get("backend_alive"))
        standalone = bool(self.status_data.get("standalone"))
        net = self.status_data.get("network")
        net_error = self.status_data.get("network_error", "")

        if net is None:
            net_text = f"不可用 ({net_error})"
            net_pair = _COLOR_ERR
        elif net.get("ws") and net.get("wss") and net.get("execution_ready"):
            net_text = f"正常 (libcurl {net.get('libcurl_version', '')}，WS/WSS 可用)"
            net_pair = _COLOR_OK
        else:
            net_text = "部分异常（请运行 wetypex account network 查看详情）"
            net_pair = _COLOR_WARN

        rows: list[tuple[str, str, int]] = [
            (
                "原版运行时",
                f"已就绪 ({rt.get('runtime_version') or rt.get('supported_runtime_version', '')})"
                if rt.get("runtime_installed")
                else f"缺失 {len(rt.get('missing_runtime', []))} 项文件",
                _COLOR_OK if rt.get("runtime_installed") else _COLOR_ERR,
            ),
            ("支持版本", str(rt.get("supported_runtime_version", "-")), _COLOR_NORMAL),
            ("输入法后端", "运行中" if alive else "未运行", _COLOR_OK if alive else _COLOR_WARN),
            ("运行模式", "单机模式（离线）" if standalone else "联网模式", _COLOR_NORMAL),
            ("网络与执行桥", net_text, net_pair),
            ("配置文件", str(paths.config_path()), _COLOR_NORMAL),
            ("运行时目录", str(paths.runtime_dir()), _COLOR_NORMAL),
            ("状态目录", str(paths.state_dir()), _COLOR_NORMAL),
            ("账户目录", str(paths.account_dir()), _COLOR_NORMAL),
        ]
        if net is not None:
            rows.extend([
                ("CPU 指令集", "满足要求" if net.get("execution_ready") else "不满足要求", _COLOR_OK if net.get("execution_ready") else _COLOR_ERR),
                ("IPv6", "支持" if net.get("ipv6") else "不支持", _COLOR_NORMAL),
                ("json-c 版本", str(net.get("json_c_version", "-")), _COLOR_NORMAL),
            ])
        total = len(rows)
        self.status_scroll = _scroll_window(self.status_cursor, self.status_scroll, body_h, total)
        for offset in range(body_h):
            idx = self.status_scroll + offset
            if idx >= total:
                break
            label, value, pair = rows[idx]
            y = top + offset
            is_sel = idx == self.status_cursor
            if is_sel:
                _safe_addstr(
                    self.stdscr,
                    y,
                    0,
                    f"  {ui.pad_right(label, 16)} : {value}",
                    _attr(self.use_color, _COLOR_SELECTED, curses.A_BOLD),
                    fill=True,
                )
            else:
                _safe_addstr(self.stdscr, y, 2, f"{ui.pad_right(label, 16)} : ", _attr(self.use_color, _COLOR_DIM))
                _safe_addstr(self.stdscr, y, 2 + 16 + 3, value, _attr(self.use_color, pair))

    def _render(self) -> None:
        self.stdscr.erase()
        _, width = self.stdscr.getmaxyx()
        top, body_h = self._render_chrome()
        if body_h > 0:
            tab_key = TABS[self.tab_index][0]
            if tab_key == "settings":
                self._render_settings(top, body_h, width)
            elif tab_key == "hotwords":
                self._render_hotwords(top, body_h, width)
            elif tab_key == "account":
                self._render_account(top, body_h, width)
            elif tab_key == "status":
                self._render_status(top, body_h, width)
        self.stdscr.refresh()

    # ---------- Key handlers ----------

    def _adjust_setting(self, spec: config.OptionSpec, direction: int, activate: bool = False) -> None:
        current = self.settings_values[spec.key]
        if spec.kind == "bool":
            self.settings_values[spec.key] = not bool(current)
            self._set_status(f"已修改 {spec.key}（尚未保存，按 s 保存）", "info")
        elif spec.kind == "int":
            lo = spec.min_value if spec.min_value is not None else 0
            hi = spec.max_value if spec.max_value is not None else 99
            if activate:
                nxt = current + 1
                self.settings_values[spec.key] = lo if nxt > hi else nxt
            else:
                self.settings_values[spec.key] = max(lo, min(hi, int(current) + direction))
            self._set_status(f"已修改 {spec.key} = {self.settings_values[spec.key]}（按 s 保存）", "info")
        elif spec.kind == "enum":
            keys = [k for k, _ in spec.choices]
            idx = keys.index(current) if current in keys else 0
            step = 1 if (activate or direction >= 0) else -1
            self.settings_values[spec.key] = keys[(idx + step) % len(keys)]
            self._set_status(
                f"已修改 {spec.key} = {config.format_option_value(spec, self.settings_values[spec.key])}（按 s 保存）",
                "info",
            )
        elif spec.kind == "str" and activate:
            def _edit() -> str | None:
                print(f"\n编辑 {spec.label} ({spec.key})")
                if spec.description:
                    print(f"说明: {spec.description}")
                print("直接回车保持原值，输入 - 清空。")
                return _prompt_line("新值", str(current))

            entered = _suspend_curses(self.stdscr, _edit)
            if entered is None:
                self._set_status("已取消编辑", "info")
            elif entered == "-":
                self.settings_values[spec.key] = ""
                self._set_status(f"已清空 {spec.key}（按 s 保存）", "info")
            elif entered != "":
                self.settings_values[spec.key] = entered.strip()
                self._set_status(f"已修改 {spec.key}（按 s 保存）", "info")

    def _handle_settings_key(self, ch: int, body_h: int) -> None:
        if ch in (curses.KEY_UP, ord("k")):
            self.settings_cursor = self._move_selectable(self.settings_rows, self.settings_cursor, -1, {"spec"})
        elif ch in (curses.KEY_DOWN, ord("j")):
            self.settings_cursor = self._move_selectable(self.settings_rows, self.settings_cursor, 1, {"spec"})
        elif ch == curses.KEY_PPAGE:
            self.settings_cursor = self._move_selectable(self.settings_rows, self.settings_cursor, -max(1, body_h - 1), {"spec"})
        elif ch == curses.KEY_NPAGE:
            self.settings_cursor = self._move_selectable(self.settings_rows, self.settings_cursor, max(1, body_h - 1), {"spec"})
        elif ch in (ord(" "), ord("\n"), ord("\r"), curses.KEY_ENTER):
            kind, payload = self.settings_rows[self.settings_cursor]
            if kind == "spec":
                self._adjust_setting(payload, 1, activate=True)
        elif ch in (curses.KEY_LEFT, ord("h")):
            kind, payload = self.settings_rows[self.settings_cursor]
            if kind == "spec":
                self._adjust_setting(payload, -1, activate=False)
        elif ch in (curses.KEY_RIGHT, ord("l")):
            kind, payload = self.settings_rows[self.settings_cursor]
            if kind == "spec":
                self._adjust_setting(payload, 1, activate=False)
        elif ch == ord("d"):
            kind, payload = self.settings_rows[self.settings_cursor]
            if kind == "spec":
                self.settings_values[payload.key] = payload.default
                self._set_status(f"已将 {payload.key} 恢复为默认值（按 s 保存）", "info")
        elif ch == ord("s"):
            try:
                notified = config.save_config(self.settings_values, notify=True)
                self.settings_saved = dict(self.settings_values)
                msg = "配置已保存"
                if notified:
                    msg += "，已通知 Fcitx5 重载"
                self._set_status(msg, "ok")
            except (OSError, ValueError) as error:
                self._set_status(f"保存失败: {error}", "err")
        elif ch == ord("r"):
            self._reload_settings()

    def _handle_hotwords_key(self, ch: int, body_h: int) -> None:
        if ch in (curses.KEY_UP, ord("k")) and self.hotwords:
            self.hotwords_cursor = max(0, self.hotwords_cursor - 1)
        elif ch in (curses.KEY_DOWN, ord("j")) and self.hotwords:
            self.hotwords_cursor = min(len(self.hotwords) - 1, self.hotwords_cursor + 1)
        elif ch == curses.KEY_PPAGE and self.hotwords:
            self.hotwords_cursor = max(0, self.hotwords_cursor - max(1, body_h - 2))
        elif ch == curses.KEY_NPAGE and self.hotwords:
            self.hotwords_cursor = min(len(self.hotwords) - 1, self.hotwords_cursor + max(1, body_h - 2))
        elif ch == ord("r"):
            self._load_hotwords()
        elif ch == ord("a"):
            def _add() -> tuple[str | None, str | None]:
                print("\n新增本地常用语（Ctrl+C 取消）")
                k = _prompt_line("输入码")
                if not k:
                    return None, None
                w = _prompt_line("内容")
                return k.strip(), w

            key, words = _suspend_curses(self.stdscr, _add)
            if not key or words is None or not words:
                self._set_status("已取消新增", "info")
                return
            try:
                self.hotwords = ipc.hotword_set(key, words)
                self.hotwords_error = ""
                self.hotwords_cursor = max(0, len(self.hotwords) - 1)
                self._set_status(f"已添加常用语 '{key}'", "ok")
            except (OSError, ValueError, RuntimeError) as error:
                self._set_status(f"添加失败: {error}", "err")
        elif ch in (ord("e"), ord("\n"), ord("\r"), curses.KEY_ENTER) and self.hotwords:
            item = self.hotwords[self.hotwords_cursor]
            wid = str(item.get("id", ""))
            old_key = str(item.get("key", ""))
            old_words = str(item.get("words", ""))

            def _edit() -> tuple[str | None, str | None]:
                print(f"\n编辑常用语 ID: {wid}（直接回车保留原值，Ctrl+C 取消）")
                nk = _prompt_line("输入码", old_key)
                if nk is None:
                    return None, None
                nw = _prompt_line("内容", old_words)
                if nw is None:
                    return None, None
                return (nk.strip() or old_key), (nw if nw != "" else old_words)

            new_key, new_words = _suspend_curses(self.stdscr, _edit)
            if new_key is None or new_words is None:
                self._set_status("已取消编辑", "info")
                return
            try:
                self.hotwords = ipc.hotword_set(new_key, new_words, wid)
                self.hotwords_error = ""
                self._set_status(f"已更新常用语 '{new_key}'", "ok")
            except (OSError, ValueError, RuntimeError) as error:
                self._set_status(f"更新失败: {error}", "err")
        elif ch in (ord("d"), curses.KEY_DC) and self.hotwords:
            item = self.hotwords[self.hotwords_cursor]
            wid = str(item.get("id", ""))
            key = str(item.get("key", ""))
            if not _confirm_in_bar(self.stdscr, self.use_color, f"确认删除常用语 '{key}' ({wid})?"):
                self._set_status("已取消删除", "info")
                return
            try:
                self.hotwords = ipc.hotword_delete(wid)
                self.hotwords_error = ""
                if self.hotwords:
                    self.hotwords_cursor = min(self.hotwords_cursor, len(self.hotwords) - 1)
                else:
                    self.hotwords_cursor = 0
                self._set_status(f"已删除常用语 '{key}'", "ok")
            except (OSError, ValueError, RuntimeError) as error:
                self._set_status(f"删除失败: {error}", "err")

    def _handle_account_key(self, ch: int) -> None:
        selectable = {"switch", "device"}
        if ch in (curses.KEY_UP, ord("k")):
            self.account_cursor = self._move_selectable(self.account_rows, self.account_cursor, -1, selectable)
        elif ch in (curses.KEY_DOWN, ord("j")):
            self.account_cursor = self._move_selectable(self.account_rows, self.account_cursor, 1, selectable)
        elif ch in (ord("o"), ord("r")):
            self._refresh_account_online()
        elif ch in (ord(" "), ord("\n"), ord("\r"), curses.KEY_ENTER) and self.account_rows:
            kind, payload = self.account_rows[self.account_cursor]
            if kind != "switch":
                return
            bit, label, enabled, group_id = payload
            if not group_id:
                self._set_status("尚未配对设备组，请先按 p 配对或按 o 联网刷新", "warn")
                return
            try:
                current = account.group_info(0)
                if not current.get("ok"):
                    self._set_status(f"读取开关失败 (错误 {current.get('error')})", "err")
                    return
                mask = int(current["func_switch"])
                mask = (mask & ~bit) if enabled else (mask | bit)
                result = account.set_functions(int(current["group_id"] or group_id), mask)
                if not result.get("ok"):
                    self._set_status(
                        f"更新失败 (传输错误 {result.get('error')}，服务错误 {result.get('service_error')})",
                        "err",
                    )
                    return
                self.account_info = {**current, "func_switch": mask, "has_identity": True}
                self.account_online = True
                self._rebuild_account_rows()
                self._set_status(f"已{'关闭' if enabled else '开启'}{label}", "ok")
            except (OSError, ValueError, RuntimeError) as error:
                self._set_status(f"切换失败: {error}", "err")
        elif ch == ord("s"):
            try:
                res = account.sync_now(refresh_state=False)
                self._set_status(f"已向输入核心发起同步请求 (设备组 {res['group_id']})", "ok")
            except (OSError, ValueError, RuntimeError) as error:
                self._set_status(f"触发同步失败: {error}", "err")
        elif ch == ord("c"):
            def _send() -> str | None:
                print("\n发送文本到跨设备剪贴板（Ctrl+C 取消）")
                return _prompt_line("文本")

            text = _suspend_curses(self.stdscr, _send)
            if not text:
                self._set_status("已取消发送", "info")
                return
            try:
                gid = account.resolve_group_id(None)
                res = account.send_clipboard(gid, text)
                if res.get("ok"):
                    self._set_status(f"已发送到跨设备剪贴板 (版本 {res.get('version')})", "ok")
                else:
                    self._set_status(f"发送失败 (错误 {res.get('error')})", "err")
            except (OSError, ValueError, RuntimeError) as error:
                self._set_status(f"发送失败: {error}", "err")
        elif ch == ord("u") and self.account_rows:
            kind, payload = self.account_rows[self.account_cursor]
            if kind != "device":
                self._set_status("请先将光标移动到要解绑的设备上", "warn")
                return
            dev, _ = payload
            uin = int(dev.get("uin", 0) or 0)
            name = str(dev.get("name", uin))
            if not _confirm_in_bar(self.stdscr, self.use_color, f"确认解绑设备 {name} ({uin})?"):
                self._set_status("已取消解绑", "info")
                return
            try:
                res = account.unbind(uin)
                if res.get("ok"):
                    self._refresh_account_online()
                    self._set_status(f"已解绑设备 {uin}", "ok")
                else:
                    self._set_status(f"解绑失败 (错误 {res.get('error')})", "err")
            except (OSError, ValueError, RuntimeError) as error:
                self._set_status(f"解绑失败: {error}", "err")
        elif ch == ord("p"):
            def _pair() -> None:
                print("\n=== 设备配对 ===")
                try:
                    init = account.pairing_code()
                    if not init.get("ok"):
                        print(f"获取配对码失败 (错误码 {init.get('error')})")
                        _pause_return()
                        return
                    code = init["match_code"]
                    print(f"请在手机微信输入法中输入 6 位匹配码: {code}")
                    print("正在等待手机端确认（按 Ctrl+C 可取消）...", flush=True)
                    deadline = time.monotonic() + 120
                    while time.monotonic() < deadline:
                        st = account.pairing_status(code)
                        if not st.get("ok"):
                            print(f"查询配对状态失败 (错误码 {st.get('error')})")
                            break
                        code_state = st["status"]
                        if code_state == 1:
                            confirmed = account.confirm_bind(st["bind_id"])
                            if confirmed.get("ok"):
                                print(f"配对成功！设备组 ID: {confirmed.get('group_id')}")
                            else:
                                print(
                                    f"确认绑定失败 (传输错误 {confirmed.get('error')}，服务错误 {confirmed.get('service_error')})"
                                )
                            break
                        if code_state in (2, 3):
                            print(account.STATUS_LABELS.get(code_state, "配对未完成"))
                            break
                        time.sleep(2)
                    else:
                        print("等待手机确认超时，请重试")
                except KeyboardInterrupt:
                    print("\n已取消配对。")
                except (OSError, ValueError, RuntimeError) as error:
                    print(f"配对出错: {error}")
                _pause_return()

            _suspend_curses(self.stdscr, _pair)
            self._load_account_cache()
            self._set_status("配对流程已结束，可按 o 刷新在线状态", "info")

    def _handle_status_key(self, ch: int) -> None:
        max_row = 11 if self.status_data.get("network") is not None else 8
        if ch in (curses.KEY_UP, ord("k")):
            self.status_cursor = max(0, self.status_cursor - 1)
        elif ch in (curses.KEY_DOWN, ord("j")):
            self.status_cursor = min(max_row, self.status_cursor + 1)
        elif ch == ord("r"):
            self._load_status()
        elif ch == ord("c"):
            def _check() -> None:
                print("\n=== 运行时与传输桥自检 ===")
                try:
                    res = runtime.validate_runtime(check_transport=True)
                    print(f"运行时文件: {'完整' if res['runtime_installed'] else '缺失'}")
                    print(f"核心输入校验: {'通过' if res['core_ready'] else '失败'}")
                    print(f"传输桥校验: {'已执行' if res['transport_checked'] else '未执行'}")
                    if res.get("core_error"):
                        print(f"失败详情: {res['core_error']}")
                except (OSError, ValueError, RuntimeError) as error:
                    print(f"自检出错: {error}")
                _pause_return()

            _suspend_curses(self.stdscr, _check)
            self._load_status()
        elif ch == ord("i"):
            def _install() -> None:
                print("\n=== 下载并安装原版运行时 ===")
                ans = _prompt_line("输入 yes 确认接受上游使用条款并开始下载")
                if (ans or "").strip().lower() != "yes":
                    print("已取消安装。")
                    _pause_return()
                    return
                try:
                    res = runtime.install_from_download(progress_cb=lambda m: print(m, flush=True))
                    print(f"安装完成: {res['runtime']} ({res['runtime_version']})")
                except KeyboardInterrupt:
                    print("\n已取消下载。")
                except (OSError, ValueError, RuntimeError) as error:
                    print(f"安装失败: {error}")
                _pause_return()

            _suspend_curses(self.stdscr, _install)
            self._load_status()
        elif ch == ord("a"):
            def _archive() -> None:
                print("\n=== 从本地官方 ZIP 安装运行时 ===")
                ans = _prompt_line("输入 ZIP 安装包路径")
                if not ans:
                    print("已取消安装。")
                    _pause_return()
                    return
                archive_path = pathlib.Path(ans.strip()).expanduser()
                if not archive_path.is_file():
                    print(f"找不到文件: {archive_path}")
                    _pause_return()
                    return
                try:
                    print(f"正在校验并解包: {archive_path}")
                    res = runtime.install_from_archive(archive_path)
                    print(f"安装完成: {res['runtime']} ({res['runtime_version']})")
                except (OSError, ValueError, RuntimeError) as error:
                    print(f"安装失败: {error}")
                _pause_return()

            _suspend_curses(self.stdscr, _archive)
            self._load_status()

    def run(self) -> int:
        try:
            curses.curs_set(0)
        except curses.error:
            pass
        self.stdscr.keypad(True)
        self._on_enter_tab()

        while True:
            self._render()
            height, _ = self.stdscr.getmaxyx()
            body_h = max(1, height - 5)
            ch = self.stdscr.getch()
            if ch == curses.KEY_RESIZE:
                continue
            if ch in (ord("q"), 27):  # q or Esc
                if self._settings_dirty() and not self.confirm_quit:
                    self.confirm_quit = True
                    self._set_status("有未保存的设置更改：按 s 保存，或再按 q/Esc 放弃退出", "warn")
                    continue
                return 0
            self.confirm_quit = False

            if ch == ord("\t"):
                self.tab_index = (self.tab_index + 1) % len(TABS)
                self._on_enter_tab()
                continue
            if ch == curses.KEY_BTAB:
                self.tab_index = (self.tab_index - 1) % len(TABS)
                self._on_enter_tab()
                continue
            if ch in (ord("1"), ord("2"), ord("3"), ord("4")):
                self.tab_index = ch - ord("1")
                self._on_enter_tab()
                continue

            tab_key = TABS[self.tab_index][0]
            if tab_key == "settings":
                self._handle_settings_key(ch, body_h)
            elif tab_key == "hotwords":
                self._handle_hotwords_key(ch, body_h)
            elif tab_key == "account":
                self._handle_account_key(ch)
            elif tab_key == "status":
                self._handle_status_key(ch)


def run_tui(initial_tab: str = "settings") -> int:
    if not (sys.stdin.isatty() and sys.stdout.isatty()):
        ui.print_error("TUI 需要在交互式终端中运行")
        return 2
    locale.setlocale(locale.LC_ALL, "")
    os.environ.setdefault("ESCDELAY", "25")

    def _entry(stdscr) -> int:
        app = _WeTypeXTui(stdscr, initial_tab=initial_tab)
        return app.run()

    return int(curses.wrapper(_entry))
