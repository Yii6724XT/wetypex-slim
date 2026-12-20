"""Account and cross-device sync tab for the WeTypeX curses TUI."""
from __future__ import annotations

import curses
import time
from typing import Any

from . import account, paths, ui
from . import tui_core as core

_SYNC_SWITCHES: tuple[tuple[int, str], ...] = (
    (1, "跨设备剪贴板"),
    (2, "常用语同步"),
    (4, "个人词库同步"),
)


class AccountTab:
    key = "account"
    label = "3 账户同步"
    hint = "Tab/1-4 切页  ↑↓/jk 移动  Space 开关  o 联网刷新  s 同步  c 发文本  p 配对  u 解绑  q 退出"

    def __init__(self, app) -> None:
        self.app = app
        self.info: dict = {}
        self.online = False
        self.error = ""
        self.rows: list[tuple[str, Any]] = []
        self.cursor = 0
        self.scroll = 0
        self._load_cache()

    def on_enter(self) -> None:
        pass

    def _rebuild_rows(self) -> None:
        rows: list[tuple[str, Any]] = []
        group_id = int(self.info.get("group_id", 0) or 0)
        func_switch = int(self.info.get("func_switch", 0) or 0)
        self_uin = int(self.info.get("self_uin", 0) or 0)

        rows.append(("group", "同步开关"))
        for bit, label in _SYNC_SWITCHES:
            rows.append(("switch", (bit, label, bool(func_switch & bit), group_id)))

        devices = list(self.info.get("devices") or [])
        if devices:
            rows.append(("group", f"已绑定设备（{len(devices)} 台）"))
            for dev in devices:
                rows.append(("device", (dev, self_uin)))

        self.rows = rows
        selectable = [i for i, (kind, _) in enumerate(rows) if kind in ("switch", "device")]
        if selectable:
            if self.cursor not in selectable:
                self.cursor = selectable[0]
        else:
            self.cursor = 0

    def _load_cache(self) -> None:
        identity = paths.read_json(paths.account_dir() / "identity.json", {})
        sync_state = paths.read_json(paths.state_dir() / "sync-state.json", {})
        if not isinstance(identity, dict):
            identity = {}
        if not isinstance(sync_state, dict):
            sync_state = {}
        self.info = {
            "has_identity": bool(identity.get("uin")),
            "self_uin": int(identity.get("uin", 0) or 0),
            "group_id": int(sync_state.get("group_id", 0) or 0),
            "func_switch": int(sync_state.get("func_switch", 0) or 0),
            "devices": [],
        }
        self.online = False
        self.error = ""
        self._rebuild_rows()

    def _refresh_online(self) -> None:
        self.app.set_status("正在联网查询设备组状态...", "info")
        self.app.render()
        try:
            info = account.group_info(0)
            if not info.get("ok"):
                self.error = (
                    f"获取设备组失败 (传输错误 {info.get('error')}，服务错误 {info.get('service_error')})"
                )
                self.app.set_status(self.error, "err")
                return
            self.info = {**info, "has_identity": True}
            self.online = True
            self.error = ""
            self._rebuild_rows()
            self.app.set_status("已刷新在线设备组状态", "ok")
        except (OSError, ValueError, RuntimeError) as error:
            self.error = str(error)
            self.app.set_status(f"查询失败: {error}", "err")

    def render(self, top: int, body_h: int, _width: int) -> None:
        stdscr = self.app.stdscr
        use_color = self.app.use_color
        group_id = int(self.info.get("group_id", 0) or 0)
        self_uin = int(self.info.get("self_uin", 0) or 0)
        has_id = bool(self.info.get("has_identity"))
        source = "在线" if self.online else "本地缓存，按 o 联网刷新"
        state_str = (
            f"已关联设备组 {group_id}"
            if group_id
            else ("已初始化身份，未配对" if has_id else "未初始化")
        )
        summary = f"配对状态: {state_str}  |  本机 UIN: {self_uin or '-'}  ({source})"
        core.safe_addstr(
            stdscr,
            top,
            1,
            summary,
            core.attr(use_color, core.COLOR_OK if group_id else core.COLOR_WARN),
        )
        row_offset = 1
        if self.error:
            core.safe_addstr(
                stdscr,
                top + 1,
                1,
                f"错误: {self.error}",
                core.attr(use_color, core.COLOR_ERR),
            )
            row_offset = 2

        list_top = top + row_offset
        list_h = max(0, body_h - row_offset)
        total = len(self.rows)
        self.scroll = core.scroll_window(self.cursor, self.scroll, list_h, total)
        for offset in range(list_h):
            idx = self.scroll + offset
            if idx >= total:
                break
            kind, payload = self.rows[idx]
            y = list_top + offset
            if kind == "group":
                core.safe_addstr(
                    stdscr,
                    y,
                    1,
                    f"── {payload} ──",
                    core.attr(use_color, core.COLOR_GROUP, curses.A_BOLD),
                )
                continue
            is_sel = idx == self.cursor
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
                line = (
                    f"  {ui.pad_right(str(uin), 16)}  {ui.pad_right(name, 22)}"
                    f"  {ui.pad_right(platform, 14)}  {ui.pad_right(version, 12)}  {bound}"
                )
            row_attr = (
                core.attr(use_color, core.COLOR_SELECTED, curses.A_BOLD)
                if is_sel
                else core.attr(use_color, core.COLOR_NORMAL)
            )
            core.safe_addstr(stdscr, y, 0, line, row_attr, fill=is_sel)

    def _toggle_switch(self) -> None:
        kind, payload = self.rows[self.cursor]
        if kind != "switch":
            return
        bit, label, enabled, group_id = payload
        if not group_id:
            self.app.set_status("尚未配对设备组，请先按 p 配对或按 o 联网刷新", "warn")
            return
        try:
            current = account.group_info(0)
            if not current.get("ok"):
                self.app.set_status(f"读取开关失败 (错误 {current.get('error')})", "err")
                return
            mask = int(current["func_switch"])
            mask = (mask & ~bit) if enabled else (mask | bit)
            result = account.set_functions(int(current["group_id"] or group_id), mask)
            if not result.get("ok"):
                self.app.set_status(
                    f"更新失败 (传输错误 {result.get('error')}，服务错误 {result.get('service_error')})",
                    "err",
                )
                return
            self.info = {**current, "func_switch": mask, "has_identity": True}
            self.online = True
            self._rebuild_rows()
            self.app.set_status(f"已{'关闭' if enabled else '开启'}{label}", "ok")
        except (OSError, ValueError, RuntimeError) as error:
            self.app.set_status(f"切换失败: {error}", "err")

    def _send_text(self) -> None:
        def _prompt() -> str | None:
            print("\n发送文本到跨设备剪贴板（Ctrl+C 取消）")
            return core.prompt_line("文本")

        text = core.suspend_curses(self.app.stdscr, _prompt)
        if not text:
            self.app.set_status("已取消发送", "info")
            return
        try:
            gid = account.resolve_group_id(None)
            res = account.send_clipboard(gid, text)
            if res.get("ok"):
                self.app.set_status(f"已发送到跨设备剪贴板 (版本 {res.get('version')})", "ok")
            else:
                self.app.set_status(f"发送失败 (错误 {res.get('error')})", "err")
        except (OSError, ValueError, RuntimeError) as error:
            self.app.set_status(f"发送失败: {error}", "err")

    def _unbind_device(self) -> None:
        kind, payload = self.rows[self.cursor]
        if kind != "device":
            self.app.set_status("请先将光标移动到要解绑的设备上", "warn")
            return
        dev, _ = payload
        uin = int(dev.get("uin", 0) or 0)
        name = str(dev.get("name", uin))
        if not core.confirm_in_bar(
            self.app.stdscr, self.app.use_color, f"确认解绑设备 {name} ({uin})?"
        ):
            self.app.set_status("已取消解绑", "info")
            return
        try:
            res = account.unbind(uin)
            if res.get("ok"):
                self._refresh_online()
                self.app.set_status(f"已解绑设备 {uin}", "ok")
            else:
                self.app.set_status(f"解绑失败 (错误 {res.get('error')})", "err")
        except (OSError, ValueError, RuntimeError) as error:
            self.app.set_status(f"解绑失败: {error}", "err")

    def _pair(self) -> None:
        def _run() -> None:
            print("\n=== 设备配对 ===")
            try:
                init = account.pairing_code()
                if not init.get("ok"):
                    print(f"获取配对码失败 (错误码 {init.get('error')})")
                    core.pause_return()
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
            core.pause_return()

        core.suspend_curses(self.app.stdscr, _run)
        self._load_cache()
        self.app.set_status("配对流程已结束，可按 o 刷新在线状态", "info")

    def handle_key(self, ch: int, _body_h: int) -> None:
        selectable = {"switch", "device"}
        if ch in (curses.KEY_UP, ord("k")):
            self.cursor = core.move_selectable(self.rows, self.cursor, -1, selectable)
        elif ch in (curses.KEY_DOWN, ord("j")):
            self.cursor = core.move_selectable(self.rows, self.cursor, 1, selectable)
        elif ch in (ord("o"), ord("r")):
            self._refresh_online()
        elif ch in (ord(" "), ord("\n"), ord("\r"), curses.KEY_ENTER) and self.rows:
            self._toggle_switch()
        elif ch == ord("s"):
            try:
                res = account.sync_now(refresh_state=False)
                self.app.set_status(f"已向输入核心发起同步请求 (设备组 {res['group_id']})", "ok")
            except (OSError, ValueError, RuntimeError) as error:
                self.app.set_status(f"触发同步失败: {error}", "err")
        elif ch == ord("c"):
            self._send_text()
        elif ch == ord("u") and self.rows:
            self._unbind_device()
        elif ch == ord("p"):
            self._pair()
