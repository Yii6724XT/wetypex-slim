"""Status and runtime management tab for the WeTypeX curses TUI."""
from __future__ import annotations

import curses
import pathlib

from . import account, ipc, paths, runtime, ui
from . import tui_core as core


class StatusTab:
    key = "status"
    label = "4 状态与运行时"
    hint = "Tab/1-4 切页  r 刷新  c 自检核心/网络  i 下载安装运行时  a 本地ZIP安装  q 退出"

    def __init__(self, app) -> None:
        self.app = app
        self.data: dict = {}
        self.loaded = False
        self.cursor = 0
        self.scroll = 0

    def on_enter(self) -> None:
        if not self.loaded:
            self.load()

    def load(self) -> None:
        self.loaded = True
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
        self.data = {
            "runtime": rt,
            "backend_alive": alive,
            "standalone": standalone,
            "network": net_info,
            "network_error": net_error,
        }
        self.app.set_status("状态信息已刷新", "ok")

    def render(self, top: int, body_h: int, _width: int) -> None:
        stdscr = self.app.stdscr
        use_color = self.app.use_color
        if not self.loaded:
            core.safe_addstr(
                stdscr, top + 1, 2, "正在读取状态...", core.attr(use_color, core.COLOR_DIM)
            )
            return
        rt = self.data.get("runtime", {})
        alive = bool(self.data.get("backend_alive"))
        standalone = bool(self.data.get("standalone"))
        net = self.data.get("network")
        net_error = self.data.get("network_error", "")

        if net is None:
            net_text = f"不可用 ({net_error})"
            net_pair = core.COLOR_ERR
        elif net.get("ws") and net.get("wss") and net.get("execution_ready"):
            net_text = f"正常 (libcurl {net.get('libcurl_version', '')}，WS/WSS 可用)"
            net_pair = core.COLOR_OK
        else:
            net_text = "部分异常（请运行 wetypex account network 查看详情）"
            net_pair = core.COLOR_WARN

        rows: list[tuple[str, str, int]] = [
            (
                "原版运行时",
                f"已就绪 ({rt.get('runtime_version') or rt.get('supported_runtime_version', '')})"
                if rt.get("runtime_installed")
                else f"缺失 {len(rt.get('missing_runtime', []))} 项文件",
                core.COLOR_OK if rt.get("runtime_installed") else core.COLOR_ERR,
            ),
            ("支持版本", str(rt.get("supported_runtime_version", "-")), core.COLOR_NORMAL),
            ("输入法后端", "运行中" if alive else "未运行", core.COLOR_OK if alive else core.COLOR_WARN),
            ("运行模式", "单机模式（离线）" if standalone else "联网模式", core.COLOR_NORMAL),
            ("网络与执行桥", net_text, net_pair),
            ("配置文件", str(paths.config_path()), core.COLOR_NORMAL),
            ("运行时目录", str(paths.runtime_dir()), core.COLOR_NORMAL),
            ("状态目录", str(paths.state_dir()), core.COLOR_NORMAL),
            ("账户目录", str(paths.account_dir()), core.COLOR_NORMAL),
        ]
        if net is not None:
            rows.extend([
                (
                    "CPU 指令集",
                    "满足要求" if net.get("execution_ready") else "不满足要求",
                    core.COLOR_OK if net.get("execution_ready") else core.COLOR_ERR,
                ),
                ("IPv6", "支持" if net.get("ipv6") else "不支持", core.COLOR_NORMAL),
                ("json-c 版本", str(net.get("json_c_version", "-")), core.COLOR_NORMAL),
            ])
        total = len(rows)
        self.scroll = core.scroll_window(self.cursor, self.scroll, body_h, total)
        for offset in range(body_h):
            idx = self.scroll + offset
            if idx >= total:
                break
            label, value, pair = rows[idx]
            y = top + offset
            if idx == self.cursor:
                core.safe_addstr(
                    stdscr,
                    y,
                    0,
                    f"  {ui.pad_right(label, 16)} : {value}",
                    core.attr(use_color, core.COLOR_SELECTED, curses.A_BOLD),
                    fill=True,
                )
            else:
                core.safe_addstr(
                    stdscr, y, 2, f"{ui.pad_right(label, 16)} : ", core.attr(use_color, core.COLOR_DIM)
                )
                core.safe_addstr(stdscr, y, 2 + 16 + 3, value, core.attr(use_color, pair))

    def _run_check(self) -> None:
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
            core.pause_return()

        core.suspend_curses(self.app.stdscr, _check)
        self.load()

    def _run_download_install(self) -> None:
        def _install() -> None:
            print("\n=== 下载并安装原版运行时 ===")
            ans = core.prompt_line("输入 yes 确认接受上游使用条款并开始下载")
            if (ans or "").strip().lower() != "yes":
                print("已取消安装。")
                core.pause_return()
                return
            try:
                res = runtime.install_from_download(progress_cb=lambda m: print(m, flush=True))
                print(f"安装完成: {res['runtime']} ({res['runtime_version']})")
            except KeyboardInterrupt:
                print("\n已取消下载。")
            except (OSError, ValueError, RuntimeError) as error:
                print(f"安装失败: {error}")
            core.pause_return()

        core.suspend_curses(self.app.stdscr, _install)
        self.load()

    def _run_archive_install(self) -> None:
        def _archive() -> None:
            print("\n=== 从本地官方 ZIP 安装运行时 ===")
            ans = core.prompt_line("输入 ZIP 安装包路径")
            if not ans:
                print("已取消安装。")
                core.pause_return()
                return
            archive_path = pathlib.Path(ans.strip()).expanduser()
            if not archive_path.is_file():
                print(f"找不到文件: {archive_path}")
                core.pause_return()
                return
            try:
                print(f"正在校验并解包: {archive_path}")
                res = runtime.install_from_archive(archive_path)
                print(f"安装完成: {res['runtime']} ({res['runtime_version']})")
            except (OSError, ValueError, RuntimeError) as error:
                print(f"安装失败: {error}")
            core.pause_return()

        core.suspend_curses(self.app.stdscr, _archive)
        self.load()

    def handle_key(self, ch: int, _body_h: int) -> None:
        max_row = 11 if self.data.get("network") is not None else 8
        if ch in (curses.KEY_UP, ord("k")):
            self.cursor = max(0, self.cursor - 1)
        elif ch in (curses.KEY_DOWN, ord("j")):
            self.cursor = min(max_row, self.cursor + 1)
        elif ch == ord("r"):
            self.load()
        elif ch == ord("c"):
            self._run_check()
        elif ch == ord("i"):
            self._run_download_install()
        elif ch == ord("a"):
            self._run_archive_install()
