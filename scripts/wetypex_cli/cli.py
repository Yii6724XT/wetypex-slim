"""Unified Chinese command-line interface for wetypex-slim."""
import argparse
import pathlib
import sys
import time

from . import account, config, ipc, paths, runtime, tui, ui


class _ChineseArgumentParser(argparse.ArgumentParser):
    def __init__(self, *args, **kwargs):
        kwargs.setdefault("add_help", False)
        super().__init__(*args, **kwargs)
        self._positionals.title = "位置参数"
        self._optionals.title = "选项"
        self.add_argument("-h", "--help", action="help", help="显示此帮助信息并退出")

    def format_usage(self) -> str:
        return super().format_usage().replace("usage:", "用法:", 1)

    def format_help(self) -> str:
        text = super().format_help()
        return text.replace("usage:", "用法:", 1)

    def error(self, message: str):
        ui.print_error(message)
        print(f"运行 '{self.prog} --help' 查看用法。", file=sys.stderr)
        raise SystemExit(64)


def _cmd_status(args) -> int:
    rt = runtime.inspect_runtime()
    alive = ipc.backend_alive()
    cfg = paths.read_json(paths.config_path(), {})
    standalone = bool(cfg.get("standalone", False)) if isinstance(cfg, dict) else False
    identity = paths.read_json(paths.account_dir() / "identity.json", {})
    has_identity = isinstance(identity, dict) and bool(identity.get("uin"))
    sync_state = paths.read_json(paths.state_dir() / "sync-state.json", {})
    if not isinstance(sync_state, dict):
        sync_state = {}
    group_id = int(sync_state.get("group_id", 0) or 0)
    func_switch = int(sync_state.get("func_switch", 0) or 0)

    net = None
    net_error = ""
    try:
        net = account.network_info()
    except RuntimeError as error:
        net_error = str(error)

    online_group = None
    if args.online and not standalone:
        try:
            online_group = account.group_info(0)
            if online_group.get("ok"):
                group_id = int(online_group.get("group_id", 0) or 0)
                func_switch = int(online_group.get("func_switch", 0) or 0)
        except (OSError, RuntimeError, ValueError):
            online_group = None

    summary = {
        "runtime": rt,
        "backend_running": alive,
        "standalone": standalone,
        "network_bridge": net if net is not None else {"error": net_error},
        "account": {
            "identity_initialized": has_identity,
            "group_id": group_id,
            "func_switch": func_switch,
            "online_checked": bool(online_group and online_group.get("ok")),
        },
        "paths": {
            "config": str(paths.config_path()),
            "runtime": str(paths.runtime_dir()),
            "state": str(paths.state_dir()),
            "account": str(paths.account_dir()),
        },
    }
    if args.json:
        ui.print_json(summary)
        return 0

    ui.print_section("WeTypeX 状态总览")
    rt_status = (
        ui.ok_text(f"已就绪 ({rt['runtime_version'] or rt['supported_runtime_version']})")
        if rt["runtime_installed"]
        else ui.err_text(f"缺失 {len(rt['missing_runtime'])} 项文件")
    )
    if net is None:
        net_status = ui.err_text(f"不可用 ({net_error})")
    elif net.get("ws") and net.get("wss") and net.get("execution_ready"):
        net_status = ui.ok_text(f"正常 (系统 libcurl {net.get('libcurl_version', '')}，WS/WSS 可用)")
    else:
        net_status = ui.warn_text("部分异常（请运行 wetypex account network 查看详情）")

    acct_status = (
        ui.ok_text(f"已配对 (设备组 {group_id})")
        if group_id > 0
        else (ui.warn_text("已初始化身份，尚未配对设备组") if has_identity else ui.dim("未初始化"))
    )

    rows = [
        ("原版运行时", rt_status),
        ("输入法后端", ui.format_bool(alive, "运行中", "未运行")),
        ("运行模式", "单机模式（离线）" if standalone else "联网模式"),
        ("网络与执行桥", net_status),
        ("跨设备账户", acct_status),
    ]
    if group_id > 0:
        rows.append(("同步开关", ui.format_sync_switches_inline(func_switch)))
    rows.extend([
        ("配置文件", str(paths.config_path())),
        ("数据目录", str(paths.data_root())),
    ])
    ui.print_kv(rows)
    return 0


def _cmd_runtime_status(args) -> int:
    result = runtime.inspect_runtime()
    if args.json:
        ui.print_json(result)
        return 0 if result["runtime_installed"] else 1
    ui.print_section("原版运行时状态")
    rows = [
        ("运行时目录", result["runtime"]),
        ("目标架构", result["architecture"]),
        ("支持版本", result["supported_runtime_version"]),
        ("已安装版本", result["runtime_version"] or "-"),
        ("完整状态", ui.format_bool(result["runtime_installed"], "完整", "文件缺失")),
    ]
    if result["missing_runtime"]:
        rows.append(("缺失文件", ", ".join(result["missing_runtime"])))
    ui.print_kv(rows)
    return 0 if result["runtime_installed"] else 1


def _cmd_runtime_install(args) -> int:
    if not args.accept_upstream_license:
        raise ValueError("请加上 --accept-upstream-license 以确认接受上游使用条款")
    progress = None if args.json else (lambda msg: print(msg, flush=True))
    if args.archive:
        archive_path = pathlib.Path(args.archive).expanduser()
        if not archive_path.is_file():
            raise ValueError(f"找不到安装包文件: {archive_path}")
        if progress:
            progress(f"正在校验并解包本地安装包: {archive_path}")
        result = runtime.install_from_archive(archive_path)
    else:
        result = runtime.install_from_download(progress_cb=progress)
    if args.json:
        ui.print_json(result)
        return 0 if result["runtime_installed"] else 1
    print(ui.ok_text("原版运行时已准备完成。"))
    ui.print_kv([
        ("安装位置", result["runtime"]),
        ("版本", result["runtime_version"]),
    ])
    print("建议接着运行: wetypex runtime check --transport")
    return 0 if result["runtime_installed"] else 1


def _cmd_runtime_check(args) -> int:
    result = runtime.validate_runtime(check_transport=args.transport)
    if args.json:
        ui.print_json(result)
        return 0 if result["core_ready"] else 1
    ui.print_section("运行时与核心自检")
    rows = [
        ("运行时目录", result["runtime"]),
        ("运行时文件", ui.format_bool(result["runtime_installed"], "完整", "缺失")),
        ("核心输入校验", ui.format_bool(result["core_ready"], "通过", "失败")),
        ("传输桥校验", "已执行" if result["transport_checked"] else "未执行（可加 --transport）"),
    ]
    if result["core_error"]:
        rows.append(("失败详情", ui.err_text(result["core_error"])))
    ui.print_kv(rows)
    return 0 if result["core_ready"] else 1


def _cmd_account_status(args) -> int:
    info = account.group_info(args.clipboard_version)
    if args.json:
        ui.print_json(info)
        return 0 if info["ok"] else 1
    if not info["ok"]:
        ui.print_error(f"获取设备组失败 (传输错误 {info['error']}，服务错误 {info['service_error']})")
        return 1
    ui.print_section("跨设备账户")
    group_id = info["group_id"]
    self_uin = info["self_uin"]
    ui.print_kv([
        ("配对状态", ui.ok_text(f"已关联 (设备组 {group_id})") if group_id else ui.dim("未关联任何设备组")),
        ("本机 UIN", str(self_uin or "-")),
    ])

    if group_id:
        print()
        ui.print_section("同步开关")
        ui.print_kv(ui.sync_switch_rows(info["func_switch"]))

        if args.verbose:
            print()
            ui.print_section("同步游标（调试）")
            ui.print_kv([
                ("原始功能掩码", str(info["func_switch"])),
                ("剪贴板游标", str(info["clipboard_version"])),
                ("常用语游标", str(info["hotword_version"])),
            ])

    devices = info.get("devices") or []
    if devices:
        print()
        ui.print_section("已绑定设备")
        table_rows = [
            [
                str(dev.get("uin", "-")),
                f"{dev.get('name', '-')}{' (本机)' if self_uin and int(dev.get('uin', 0) or 0) == int(self_uin) else ''}",
                ui.format_platform(int(dev.get("platform", 0) or 0)),
                str(dev.get("client_version", "-")),
                ui.format_timestamp(int(dev.get("bind_time", 0) or 0)),
            ]
            for dev in devices
        ]
        ui.print_table(["UIN", "设备名称", "平台", "版本", "绑定时间"], table_rows)
    return 0


def _cmd_account_pair(args) -> int:
    init = account.pairing_code()
    if not init["ok"]:
        if args.json:
            ui.print_json(init)
            return 1
        ui.print_error(f"获取配对码失败 (错误码 {init['error']})")
        return 1
    code = init["match_code"]
    if not args.json:
        ui.print_section("设备配对")
        print(f"  请在手机微信输入法中输入 6 位匹配码: {ui.bold(code)}")
        print("  正在等待手机端确认（按 Ctrl+C 可取消）...", flush=True)

    deadline = time.monotonic() + max(10, args.timeout)
    last_status = None
    while time.monotonic() < deadline:
        st = account.pairing_status(code)
        last_status = st
        if not st["ok"]:
            if args.json:
                ui.print_json(st)
                return 1
            ui.print_error(f"查询配对状态失败 (错误码 {st['error']})")
            return 1
        state_code = st["status"]
        if state_code == 1:
            bind_id = st["bind_id"]
            if args.no_confirm:
                if args.json:
                    ui.print_json(st)
                else:
                    print(ui.ok_text("手机端已确认。"))
                    ui.print_kv([("绑定 ID", bind_id)])
                return 0
            confirmed = account.confirm_bind(bind_id)
            if args.json:
                ui.print_json({**confirmed, "match_code": code, "bind_id": bind_id})
            elif confirmed["ok"]:
                print(ui.ok_text("配对成功！"))
                ui.print_kv([("设备组 ID", str(confirmed["group_id"]))])
            else:
                ui.print_error(
                    f"确认绑定失败 (传输错误 {confirmed['error']}，服务错误 {confirmed['service_error']})"
                )
            return 0 if confirmed["ok"] else 1
        if state_code in (2, 3):
            if args.json:
                ui.print_json(st)
            else:
                ui.print_error(account.STATUS_LABELS.get(state_code, "配对未完成"))
            return 1
        time.sleep(2)

    if args.json:
        ui.print_json(last_status or {"ok": False, "status": 3, "status_name": "timeout"})
    else:
        ui.print_error("等待手机确认超时，请重试")
    return 1


def _cmd_account_unbind(args) -> int:
    result = account.unbind(args.uin)
    if args.json:
        ui.print_json(result)
        return 0 if result["ok"] else 1
    if result["ok"]:
        print(ui.ok_text(f"已解绑设备 {args.uin}。"))
        return 0
    ui.print_error(f"解绑失败 (传输错误 {result['error']}，服务错误 {result['service_error']})")
    return 1


def _cmd_account_features(args) -> int:
    updates = {
        1: args.clipboard,
        2: args.phrase,
        4: args.dictionary,
    }
    if all(v is None for v in updates.values()):
        raise ValueError("请至少指定一个开关项: --clipboard / --phrase / --dict")
    group_id = account.resolve_group_id(args.group_id)
    current = account.group_info(0)
    if not current["ok"]:
        raise RuntimeError(f"无法读取当前设备组功能开关 (错误 {current['error']})")
    mask = int(current["func_switch"])
    for bit, value in updates.items():
        if value == "on":
            mask |= bit
        elif value == "off":
            mask &= ~bit
    result = account.set_functions(group_id, mask)
    if args.json:
        ui.print_json(result)
        return 0 if result["ok"] else 1
    if result["ok"]:
        print(ui.ok_text(f"已更新设备组 {group_id} 的同步开关："))
        ui.print_kv(ui.sync_switch_rows(mask))
        return 0
    ui.print_error(f"更新失败 (传输错误 {result['error']}，服务错误 {result['service_error']})")
    return 1


def _cmd_account_send(args) -> int:
    group_id = account.resolve_group_id(args.group_id)
    result = account.send_clipboard(group_id, args.text)
    if args.json:
        ui.print_json(result)
        return 0 if result["ok"] else 1
    if result["ok"]:
        print(ui.ok_text("已发送到跨设备剪贴板。"))
        ui.print_kv([("设备组 ID", str(group_id)), ("剪贴板版本", str(result["version"]))])
        return 0
    ui.print_error(f"发送失败 (传输错误 {result['error']}，服务错误 {result['service_error']})")
    return 1


def _cmd_account_network(args) -> int:
    info = account.network_info()
    if args.json:
        ui.print_json(info)
        return 0 if (info.get("ws") and info.get("wss") and info.get("execution_ready")) else 1
    ui.print_section("网络桥与执行环境")
    ui.print_kv([
        ("架构", str(info.get("architecture", "-"))),
        ("执行模式", str(info.get("execution_provider", "-"))),
        ("CPU 指令集", ui.format_bool(bool(info.get("execution_ready")), "满足要求", "不满足要求")),
        ("libcurl 来源", str(info.get("provider", "-"))),
        ("libcurl 版本", str(info.get("libcurl_version", "-"))),
        ("WS / WSS", ui.format_bool(bool(info.get("ws") and info.get("wss")), "均支持", "不完整")),
        ("IPv6", ui.format_bool(bool(info.get("ipv6")), "支持", "不支持")),
        ("json-c 版本", str(info.get("json_c_version", "-"))),
        ("UTF-8 JSON", ui.format_bool(bool(info.get("utf8_json")), "正常", "异常")),
        ("建连策略", str(info.get("address_policy", "-"))),
    ])
    return 0 if (info.get("ws") and info.get("wss") and info.get("execution_ready")) else 1


def _cmd_sync(args) -> int:
    result = account.sync_now(refresh_state=args.refresh_state)
    if args.json:
        ui.print_json(result)
        return 0
    print(ui.ok_text("已向输入核心发起同步请求。"))
    ui.print_kv([
        ("设备组 ID", str(result["group_id"])),
        ("常用语同步", ui.format_bool(result["phrases_enabled"], "已开启", "未开启")),
        ("个人词库同步", ui.format_bool(result["dictionary_enabled"], "已开启", "未开启")),
    ])
    return 0


def _cmd_hotword_list(args) -> int:
    words = ipc.hotword_list()
    if args.json:
        ui.print_json(words)
        return 0
    if not words:
        print("（暂无本地常用语）")
        return 0
    ui.print_table(
        ["ID", "输入码", "内容"],
        [[str(item.get("id", "")), str(item.get("key", "")), str(item.get("words", ""))] for item in words],
    )
    return 0


def _cmd_hotword_set(args) -> int:
    words = ipc.hotword_set(args.key, args.words, args.id or "")
    if args.json:
        ui.print_json({"ok": True, "count": len(words)})
        return 0
    action = "已更新常用语" if args.id else "已添加常用语"
    print(ui.ok_text(f"{action}（当前共 {len(words)} 条）。"))
    return 0


def _cmd_hotword_del(args) -> int:
    words = ipc.hotword_delete(args.id)
    if args.json:
        ui.print_json({"ok": True, "count": len(words)})
        return 0
    print(ui.ok_text(f"已删除常用语 {args.id}（当前共 {len(words)} 条）。"))
    return 0


def _cmd_config_list(args) -> int:
    values = config.load_config()
    if args.json:
        ui.print_json({spec.key: values[spec.key] for spec in config.CONFIG_SPECS})
        return 0
    ui.print_section(f"WeTypeX 配置 ({paths.config_path()})")
    rows = [
        [
            spec.key,
            config.spec_display_label(spec, include_frontend=True),
            config.format_option_value(spec, values[spec.key]),
            spec.group,
        ]
        for spec in config.CONFIG_SPECS
    ]
    ui.print_table(["键名", "名称", "当前值", "分组"], rows)
    return 0


def _cmd_config_get(args) -> int:
    spec = config.get_spec(args.key)
    values = config.load_config()
    value = values[spec.key]
    if args.json:
        ui.print_json({"key": spec.key, "value": value, "default": spec.default})
        return 0
    if spec.kind == "bool":
        print("true" if value else "false")
    else:
        print(value)
    return 0


def _cmd_config_set(args) -> int:
    spec = config.get_spec(args.key)
    value = config.parse_option_value(spec, args.value)
    notified = config.save_config({spec.key: value}, notify=True)
    if args.json:
        ui.print_json({"ok": True, "key": spec.key, "value": value, "reloaded": notified})
        return 0
    msg = f"已设置 {spec.key} = {config.format_option_value(spec, value)}"
    if notified:
        msg += "（已通知 Fcitx5 重载）"
    elif spec.frontend == "ibus" and config.detect_active_frontend() == "ibus":
        msg += "（IBus 将自动重载）"
    print(ui.ok_text(msg))
    return 0


def _cmd_config_reset(args) -> int:
    spec = config.get_spec(args.key)
    notified = config.save_config({spec.key: spec.default}, notify=True)
    if args.json:
        ui.print_json({"ok": True, "key": spec.key, "value": spec.default, "reloaded": notified})
        return 0
    msg = f"已重置 {spec.key} 为默认值 {config.format_option_value(spec, spec.default)}"
    if notified:
        msg += "（已通知 Fcitx5 重载）"
    elif spec.frontend == "ibus" and config.detect_active_frontend() == "ibus":
        msg += "（IBus 将自动重载）"
    print(ui.ok_text(msg))
    return 0


def _cmd_tui(args) -> int:
    return tui.run_tui(initial_tab=args.tab)


def build_parser() -> _ChineseArgumentParser:
    parser = _ChineseArgumentParser(
        prog="wetypex",
        description="WeTypeX (wetypex-slim) 管理工具（无参数运行打开交互式 TUI）",
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    top = parser.add_subparsers(title="命令", dest="command", metavar="<命令>")
    top.required = False

    p_tui = top.add_parser("tui", help="打开交互式终端管理面板", description="使用 curses TUI 管理配置、常用语、账户同步与运行时")
    p_tui.add_argument(
        "--tab",
        choices=("settings", "hotwords", "account", "status"),
        default="settings",
        help="启动时打开的页签",
    )
    p_tui.set_defaults(func=_cmd_tui)

    p_status = top.add_parser("status", help="总览运行时、后端、网络桥与账户状态", description="总览 WeTypeX 当前运行状态")
    p_status.add_argument("--online", action="store_true", help="同时联网查询最新设备组状态")
    p_status.add_argument("--json", action="store_true", help="以 JSON 格式输出")
    p_status.set_defaults(func=_cmd_status)

    p_runtime = top.add_parser("runtime", help="管理原版输入法运行时", description="下载、校验并查看原版 macOS x86_64 运行时")
    rt_sub = p_runtime.add_subparsers(title="子命令", dest="subcommand", metavar="<子命令>")
    rt_sub.required = True

    p_rt_status = rt_sub.add_parser("status", help="查看运行时状态")
    p_rt_status.add_argument("--json", action="store_true", help="以 JSON 格式输出")
    p_rt_status.set_defaults(func=_cmd_runtime_status)

    p_rt_install = rt_sub.add_parser("install", help="下载或导入官方安装包")
    src_group = p_rt_install.add_mutually_exclusive_group(required=True)
    src_group.add_argument("--download", action="store_true", help="从官方服务下载安装包")
    src_group.add_argument("--archive", metavar="路径", help="使用本地官方 ZIP 安装包")
    p_rt_install.add_argument("--accept-upstream-license", action="store_true", help="确认接受上游使用条款")
    p_rt_install.add_argument("--json", action="store_true", help="以 JSON 格式输出")
    p_rt_install.set_defaults(func=_cmd_runtime_install)

    p_rt_check = rt_sub.add_parser("check", help="校验输入核心与传输桥")
    p_rt_check.add_argument("--transport", action="store_true", help="同时检查 WS/WSS 网络传输桥")
    p_rt_check.add_argument("--json", action="store_true", help="以 JSON 格式输出")
    p_rt_check.set_defaults(func=_cmd_runtime_check)

    p_account = top.add_parser("account", help="账户配对与跨设备同步管理", description="管理设备配对、同步开关与网络诊断")
    ac_sub = p_account.add_subparsers(title="子命令", dest="subcommand", metavar="<子命令>")
    ac_sub.required = True

    p_ac_status = ac_sub.add_parser("status", help="查看设备组、已绑定设备与功能开关")
    p_ac_status.add_argument("-v", "--verbose", action="store_true", help="显示底层同步游标与原始功能掩码")
    p_ac_status.add_argument("--clipboard-version", type=int, default=0, metavar="版本", help="指定剪贴板同步游标")
    p_ac_status.add_argument("--json", action="store_true", help="以 JSON 格式输出")
    p_ac_status.set_defaults(func=_cmd_account_status)

    p_ac_pair = ac_sub.add_parser("pair", help="交互式配对新设备")
    p_ac_pair.add_argument("--timeout", type=int, default=120, metavar="秒", help="等待手机确认超时时间（默认 120）")
    p_ac_pair.add_argument("--no-confirm", action="store_true", help="仅等待手机确认，不自动调用确认绑定")
    p_ac_pair.add_argument("--json", action="store_true", help="以 JSON 格式输出")
    p_ac_pair.set_defaults(func=_cmd_account_pair)

    p_ac_unbind = ac_sub.add_parser("unbind", help="解绑指定设备")
    p_ac_unbind.add_argument("uin", type=int, metavar="UIN", help="要解绑的设备 UIN")
    p_ac_unbind.add_argument("--json", action="store_true", help="以 JSON 格式输出")
    p_ac_unbind.set_defaults(func=_cmd_account_unbind)

    p_ac_features = ac_sub.add_parser("features", help="按名称开关跨设备同步项")
    p_ac_features.add_argument("--clipboard", choices=("on", "off"), help="跨设备剪贴板")
    p_ac_features.add_argument("--phrase", choices=("on", "off"), help="常用语同步")
    p_ac_features.add_argument("--dict", dest="dictionary", choices=("on", "off"), help="个人词库同步")
    p_ac_features.add_argument("--group-id", type=int, metavar="ID", help="显式指定设备组 ID")
    p_ac_features.add_argument("--json", action="store_true", help="以 JSON 格式输出")
    p_ac_features.set_defaults(func=_cmd_account_features)

    p_ac_send = ac_sub.add_parser("send", help="发送文本到跨设备剪贴板")
    p_ac_send.add_argument("text", metavar="文本", help="要发送的文本内容")
    p_ac_send.add_argument("--group-id", type=int, metavar="ID", help="显式指定设备组 ID")
    p_ac_send.add_argument("--json", action="store_true", help="以 JSON 格式输出")
    p_ac_send.set_defaults(func=_cmd_account_send)

    p_ac_net = ac_sub.add_parser("network", help="检查网络传输桥与本机执行环境")
    p_ac_net.add_argument("--json", action="store_true", help="以 JSON 格式输出")
    p_ac_net.set_defaults(func=_cmd_account_network)

    p_sync = top.add_parser("sync", help="立即触发个人词库与常用语同步", description="刷新设备组状态并请求输入核心同步")
    p_sync.add_argument("--refresh-state", action="store_true", help="仅刷新设备组状态（即使词库/常用语开关未开启）")
    p_sync.add_argument("--json", action="store_true", help="以 JSON 格式输出")
    p_sync.set_defaults(func=_cmd_sync)

    p_hw = top.add_parser("hotword", help="管理本地常用语", description="通过 control.sock 管理本地常用语")
    hw_sub = p_hw.add_subparsers(title="子命令", dest="subcommand", metavar="<子命令>")
    hw_sub.required = True

    p_hw_list = hw_sub.add_parser("list", help="列出全部常用语")
    p_hw_list.add_argument("--json", action="store_true", help="以 JSON 格式输出")
    p_hw_list.set_defaults(func=_cmd_hotword_list)

    p_hw_set = hw_sub.add_parser("set", help="新增或更新常用语")
    p_hw_set.add_argument("key", metavar="输入码", help="触发常用语的拼音/输入码")
    p_hw_set.add_argument("words", metavar="内容", help="常用语文本内容")
    p_hw_set.add_argument("id", nargs="?", metavar="ID", help="可选：要修改的常用语 ID")
    p_hw_set.add_argument("--json", action="store_true", help="以 JSON 格式输出")
    p_hw_set.set_defaults(func=_cmd_hotword_set)

    p_hw_del = hw_sub.add_parser("del", help="删除指定常用语")
    p_hw_del.add_argument("id", metavar="ID", help="要删除的常用语 ID")
    p_hw_del.add_argument("--json", action="store_true", help="以 JSON 格式输出")
    p_hw_del.set_defaults(func=_cmd_hotword_del)

    p_cfg = top.add_parser("config", help="查看或修改输入法配置（无子命令打开 TUI 设置页）", description="管理 ~/.config/wetypex-slim/config.json")
    cfg_sub = p_cfg.add_subparsers(title="子命令", dest="subcommand", metavar="<子命令>")
    cfg_sub.required = False

    p_cfg_list = cfg_sub.add_parser("list", help="列出全部配置项")
    p_cfg_list.add_argument("--json", action="store_true", help="以 JSON 格式输出")
    p_cfg_list.set_defaults(func=_cmd_config_list)

    p_cfg_get = cfg_sub.add_parser("get", help="读取指定配置项")
    p_cfg_get.add_argument("key", metavar="键名", help="配置项键名")
    p_cfg_get.add_argument("--json", action="store_true", help="以 JSON 格式输出")
    p_cfg_get.set_defaults(func=_cmd_config_get)

    p_cfg_set = cfg_sub.add_parser("set", help="设置指定配置项")
    p_cfg_set.add_argument("key", metavar="键名", help="配置项键名")
    p_cfg_set.add_argument("value", metavar="值", help="要设置的值")
    p_cfg_set.add_argument("--json", action="store_true", help="以 JSON 格式输出")
    p_cfg_set.set_defaults(func=_cmd_config_set)

    p_cfg_reset = cfg_sub.add_parser("reset", help="重置指定配置项为默认值")
    p_cfg_reset.add_argument("key", metavar="键名", help="配置项键名")
    p_cfg_reset.add_argument("--json", action="store_true", help="以 JSON 格式输出")
    p_cfg_reset.set_defaults(func=_cmd_config_reset)

    return parser


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    if args.command is None:
        if sys.stdin.isatty() and sys.stdout.isatty():
            return tui.run_tui(initial_tab="settings")
        parser.print_help(sys.stderr)
        return 2
    if args.command == "config" and args.subcommand is None:
        if sys.stdin.isatty() and sys.stdout.isatty():
            return tui.run_tui(initial_tab="settings")
        return _cmd_config_list(argparse.Namespace(json=False))
    try:
        return int(args.func(args))
    except KeyboardInterrupt:
        print("\n已取消。", file=sys.stderr)
        return 130
    except (OSError, ValueError, RuntimeError) as error:
        if getattr(args, "json", False):
            ui.print_json({"ok": False, "error": str(error)})
        else:
            ui.print_error(str(error))
        return 1
