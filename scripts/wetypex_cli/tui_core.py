"""Shared curses drawing, color, scrolling, and prompt helpers for wetypex TUI."""
from __future__ import annotations

import curses
from typing import Any, Callable

from . import ui

COLOR_NORMAL = 0
COLOR_HEADER = 1
COLOR_TAB_ACTIVE = 2
COLOR_SELECTED = 3
COLOR_GROUP = 4
COLOR_OK = 5
COLOR_WARN = 6
COLOR_ERR = 7
COLOR_DIM = 8


def init_colors() -> bool:
    if not curses.has_colors():
        return False
    try:
        curses.start_color()
        curses.use_default_colors()
        curses.init_pair(COLOR_HEADER, curses.COLOR_BLACK, curses.COLOR_CYAN)
        curses.init_pair(COLOR_TAB_ACTIVE, curses.COLOR_BLACK, curses.COLOR_GREEN)
        curses.init_pair(COLOR_SELECTED, curses.COLOR_BLACK, curses.COLOR_WHITE)
        curses.init_pair(COLOR_GROUP, curses.COLOR_CYAN, -1)
        curses.init_pair(COLOR_OK, curses.COLOR_GREEN, -1)
        curses.init_pair(COLOR_WARN, curses.COLOR_YELLOW, -1)
        curses.init_pair(COLOR_ERR, curses.COLOR_RED, -1)
        curses.init_pair(COLOR_DIM, curses.COLOR_WHITE, -1)
        return True
    except curses.error:
        return False


def attr(use_color: bool, pair: int, extra: int = 0) -> int:
    if not use_color:
        if pair == COLOR_SELECTED:
            return curses.A_REVERSE | extra
        if pair in (COLOR_HEADER, COLOR_TAB_ACTIVE):
            return curses.A_REVERSE | curses.A_BOLD | extra
        if pair == COLOR_GROUP:
            return curses.A_BOLD | extra
        if pair == COLOR_DIM:
            return curses.A_DIM | extra
        return extra
    if pair == COLOR_DIM:
        return curses.color_pair(pair) | curses.A_DIM | extra
    return curses.color_pair(pair) | extra


def safe_addstr(stdscr, y: int, x: int, text: str, text_attr: int = 0, *, fill: bool = False) -> None:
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
        stdscr.addstr(y, x, rendered, text_attr)
    except curses.error:
        pass


def suspend_curses(stdscr, fn: Callable[[], Any]) -> Any:
    curses.def_prog_mode()
    curses.endwin()
    try:
        return fn()
    finally:
        curses.reset_prog_mode()
        stdscr.clear()
        stdscr.refresh()


def pause_return() -> None:
    try:
        input("\n按回车键返回 TUI...")
    except (EOFError, KeyboardInterrupt):
        pass


def prompt_line(prompt: str, default: str = "") -> str | None:
    suffix = f" [当前: {default}]" if default else ""
    try:
        return input(f"{prompt}{suffix}: ")
    except (EOFError, KeyboardInterrupt):
        return None


def confirm_in_bar(stdscr, use_color: bool, message: str) -> bool:
    height, _ = stdscr.getmaxyx()
    safe_addstr(
        stdscr,
        max(0, height - 2),
        0,
        f" {message} (y/N)",
        attr(use_color, COLOR_WARN, curses.A_BOLD),
        fill=True,
    )
    stdscr.refresh()
    ch = stdscr.getch()
    return ch in (ord("y"), ord("Y"))


def scroll_window(cursor_row: int, scroll: int, visible_rows: int, total_rows: int) -> int:
    if visible_rows <= 0 or total_rows <= visible_rows:
        return 0
    if cursor_row < scroll:
        scroll = cursor_row
    elif cursor_row >= scroll + visible_rows:
        scroll = cursor_row - visible_rows + 1
    return max(0, min(scroll, total_rows - visible_rows))


def move_selectable(rows: list[tuple[str, Any]], current: int, delta: int, kinds: set[str]) -> int:
    selectable = [i for i, (kind, _) in enumerate(rows) if kind in kinds]
    if not selectable:
        return current
    if current not in selectable:
        return selectable[0]
    pos = selectable.index(current)
    new_pos = max(0, min(len(selectable) - 1, pos + delta))
    return selectable[new_pos]
