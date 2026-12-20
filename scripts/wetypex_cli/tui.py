"""Standard-library curses TUI shell for WeTypeX management."""
from __future__ import annotations

import curses
import locale
import os
import sys

from . import ui
from . import tui_core as core
from .tui_account import AccountTab
from .tui_hotwords import HotwordsTab
from .tui_settings import SettingsTab
from .tui_status import StatusTab


class _WeTypeXTui:
    def __init__(self, stdscr, initial_tab: str = "settings") -> None:
        self.stdscr = stdscr
        self.use_color = core.init_colors()
        self.settings_tab = SettingsTab(self)
        self.tabs = (
            self.settings_tab,
            HotwordsTab(self),
            AccountTab(self),
            StatusTab(self),
        )
        self.tab_index = next(
            (i for i, tab in enumerate(self.tabs) if tab.key == initial_tab),
            0,
        )
        self.status_msg = "就绪"
        self.status_kind = "info"  # "info" | "ok" | "warn" | "err"
        self.confirm_quit = False

    def set_status(self, message: str, kind: str = "info") -> None:
        self.status_msg = message
        self.status_kind = kind

    def _render_chrome(self) -> tuple[int, int]:
        height, width = self.stdscr.getmaxyx()
        dirty = "*" if self.settings_tab.is_dirty() else ""
        title = f" WeTypeX 管理面板{dirty}  (q 退出)"
        core.safe_addstr(
            self.stdscr,
            0,
            0,
            title,
            core.attr(self.use_color, core.COLOR_HEADER, curses.A_BOLD),
            fill=True,
        )

        x = 1
        core.safe_addstr(
            self.stdscr, 1, 0, " " * max(0, width), core.attr(self.use_color, core.COLOR_NORMAL)
        )
        for i, tab in enumerate(self.tabs):
            text = f" [{tab.label}] "
            pair = core.COLOR_TAB_ACTIVE if i == self.tab_index else core.COLOR_NORMAL
            extra = curses.A_BOLD if i == self.tab_index else 0
            core.safe_addstr(self.stdscr, 1, x, text, core.attr(self.use_color, pair, extra))
            x += ui.display_width(text) + 1

        core.safe_addstr(
            self.stdscr, 2, 0, "─" * max(0, width), core.attr(self.use_color, core.COLOR_DIM)
        )

        kind_pair = {
            "ok": core.COLOR_OK,
            "warn": core.COLOR_WARN,
            "err": core.COLOR_ERR,
        }.get(self.status_kind, core.COLOR_NORMAL)
        if height >= 4:
            core.safe_addstr(
                self.stdscr,
                height - 2,
                0,
                f" {self.status_msg}",
                core.attr(self.use_color, kind_pair),
                fill=True,
            )
        if height >= 2:
            core.safe_addstr(
                self.stdscr,
                height - 1,
                0,
                f" {self.tabs[self.tab_index].hint}",
                core.attr(self.use_color, core.COLOR_DIM),
                fill=True,
            )
        return 3, max(0, height - 5)

    def render(self) -> None:
        self.stdscr.erase()
        _, width = self.stdscr.getmaxyx()
        top, body_h = self._render_chrome()
        if body_h > 0:
            self.tabs[self.tab_index].render(top, body_h, width)
        self.stdscr.refresh()

    def run(self) -> int:
        try:
            curses.curs_set(0)
        except curses.error:
            pass
        self.stdscr.keypad(True)
        self.tabs[self.tab_index].on_enter()

        while True:
            self.render()
            height, _ = self.stdscr.getmaxyx()
            body_h = max(1, height - 5)
            ch = self.stdscr.getch()
            if ch == curses.KEY_RESIZE:
                continue
            if ch in (ord("q"), 27):  # q or Esc
                if self.settings_tab.is_dirty() and not self.confirm_quit:
                    self.confirm_quit = True
                    self.set_status("有未保存的设置更改：按 s 保存，或再按 q/Esc 放弃退出", "warn")
                    continue
                return 0
            self.confirm_quit = False

            if ch == ord("\t"):
                self.tab_index = (self.tab_index + 1) % len(self.tabs)
                self.tabs[self.tab_index].on_enter()
                continue
            if ch == curses.KEY_BTAB:
                self.tab_index = (self.tab_index - 1) % len(self.tabs)
                self.tabs[self.tab_index].on_enter()
                continue
            if ch in (ord("1"), ord("2"), ord("3"), ord("4")):
                self.tab_index = ch - ord("1")
                self.tabs[self.tab_index].on_enter()
                continue

            self.tabs[self.tab_index].handle_key(ch, body_h)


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
