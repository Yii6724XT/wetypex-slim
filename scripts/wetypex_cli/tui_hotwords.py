"""Hotwords tab for the WeTypeX curses TUI."""
from __future__ import annotations

import curses

from . import ipc, ui
from . import tui_core as core


class HotwordsTab:
    key = "hotwords"
    label = "2 常用语"
    hint = "Tab/1-4 切页  ↑↓/jk 移动  a 新增  e/Enter 编辑  d 删除  r 刷新  q 退出"

    def __init__(self, app) -> None:
        self.app = app
        self.loaded = False
        self.items: list[dict] = []
        self.error = ""
        self.cursor = 0
        self.scroll = 0

    def on_enter(self) -> None:
        if not self.loaded:
            self.load()

    def load(self) -> None:
        self.loaded = True
        try:
            self.items = ipc.hotword_list()
            self.error = ""
            self.cursor = min(self.cursor, len(self.items) - 1) if self.items else 0
            self.app.set_status(f"已加载 {len(self.items)} 条本地常用语", "ok")
        except (OSError, ValueError, RuntimeError) as error:
            self.items = []
            self.error = str(error)
            self.app.set_status(f"加载常用语失败: {error}", "err")

    def render(self, top: int, body_h: int, width: int) -> None:
        stdscr = self.app.stdscr
        use_color = self.app.use_color
        if self.error:
            core.safe_addstr(
                stdscr,
                top + 1,
                2,
                f"无法读取常用语：{self.error}",
                core.attr(use_color, core.COLOR_ERR),
            )
            core.safe_addstr(
                stdscr,
                top + 3,
                2,
                "请先启用 WeTypeX 输入法并确保后端正在运行，然后按 r 重试。",
                core.attr(use_color, core.COLOR_DIM),
            )
            return
        if not self.items:
            core.safe_addstr(
                stdscr,
                top + 1,
                2,
                "（暂无本地常用语，按 a 新增）",
                core.attr(use_color, core.COLOR_DIM),
            )
            return
        content_w = max(12, width - 38)
        header = f"  {ui.pad_right('输入码', 16)}  {ui.pad_right('内容', content_w)}  ID"
        core.safe_addstr(
            stdscr,
            top,
            0,
            header,
            core.attr(use_color, core.COLOR_GROUP, curses.A_BOLD),
        )
        list_top = top + 1
        list_h = max(0, body_h - 1)
        total = len(self.items)
        self.scroll = core.scroll_window(self.cursor, self.scroll, list_h, total)
        for offset in range(list_h):
            idx = self.scroll + offset
            if idx >= total:
                break
            item = self.items[idx]
            key = str(item.get("key", ""))
            words = str(item.get("words", "")).replace("\n", "\\n")
            wid = str(item.get("id", ""))
            line = (
                f"  {ui.pad_right(ui.truncate_width(key, 16), 16)}"
                f"  {ui.pad_right(ui.truncate_width(words, content_w), content_w)}  {wid}"
            )
            is_sel = idx == self.cursor
            row_attr = (
                core.attr(use_color, core.COLOR_SELECTED, curses.A_BOLD)
                if is_sel
                else core.attr(use_color, core.COLOR_NORMAL)
            )
            core.safe_addstr(stdscr, list_top + offset, 0, line, row_attr, fill=is_sel)

    def _add(self) -> None:
        def _prompt() -> tuple[str | None, str | None]:
            print("\n新增本地常用语（Ctrl+C 取消）")
            k = core.prompt_line("输入码")
            if not k:
                return None, None
            w = core.prompt_line("内容")
            return k.strip(), w

        key, words = core.suspend_curses(self.app.stdscr, _prompt)
        if not key or words is None or not words:
            self.app.set_status("已取消新增", "info")
            return
        try:
            self.items = ipc.hotword_set(key, words)
            self.error = ""
            self.cursor = max(0, len(self.items) - 1)
            self.app.set_status(f"已添加常用语 '{key}'", "ok")
        except (OSError, ValueError, RuntimeError) as error:
            self.app.set_status(f"添加失败: {error}", "err")

    def _edit(self) -> None:
        item = self.items[self.cursor]
        wid = str(item.get("id", ""))
        old_key = str(item.get("key", ""))
        old_words = str(item.get("words", ""))

        def _prompt() -> tuple[str | None, str | None]:
            print(f"\n编辑常用语 ID: {wid}（直接回车保留原值，Ctrl+C 取消）")
            nk = core.prompt_line("输入码", old_key)
            if nk is None:
                return None, None
            nw = core.prompt_line("内容", old_words)
            if nw is None:
                return None, None
            return (nk.strip() or old_key), (nw if nw != "" else old_words)

        new_key, new_words = core.suspend_curses(self.app.stdscr, _prompt)
        if new_key is None or new_words is None:
            self.app.set_status("已取消编辑", "info")
            return
        try:
            self.items = ipc.hotword_set(new_key, new_words, wid)
            self.error = ""
            self.app.set_status(f"已更新常用语 '{new_key}'", "ok")
        except (OSError, ValueError, RuntimeError) as error:
            self.app.set_status(f"更新失败: {error}", "err")

    def _delete(self) -> None:
        item = self.items[self.cursor]
        wid = str(item.get("id", ""))
        key = str(item.get("key", ""))
        if not core.confirm_in_bar(
            self.app.stdscr, self.app.use_color, f"确认删除常用语 '{key}' ({wid})?"
        ):
            self.app.set_status("已取消删除", "info")
            return
        try:
            self.items = ipc.hotword_delete(wid)
            self.error = ""
            self.cursor = min(self.cursor, len(self.items) - 1) if self.items else 0
            self.app.set_status(f"已删除常用语 '{key}'", "ok")
        except (OSError, ValueError, RuntimeError) as error:
            self.app.set_status(f"删除失败: {error}", "err")

    def handle_key(self, ch: int, body_h: int) -> None:
        if ch in (curses.KEY_UP, ord("k")) and self.items:
            self.cursor = max(0, self.cursor - 1)
        elif ch in (curses.KEY_DOWN, ord("j")) and self.items:
            self.cursor = min(len(self.items) - 1, self.cursor + 1)
        elif ch == curses.KEY_PPAGE and self.items:
            self.cursor = max(0, self.cursor - max(1, body_h - 2))
        elif ch == curses.KEY_NPAGE and self.items:
            self.cursor = min(len(self.items) - 1, self.cursor + max(1, body_h - 2))
        elif ch == ord("r"):
            self.load()
        elif ch == ord("a"):
            self._add()
        elif ch in (ord("e"), ord("\n"), ord("\r"), curses.KEY_ENTER) and self.items:
            self._edit()
        elif ch in (ord("d"), curses.KEY_DC) and self.items:
            self._delete()
