# 故障排查

## 快速自检

```bash
fcitx5-wetypex-setup --status
fcitx5-wetypex-setup --check --transport
fcitx5-wetypex-account network-info
fcitx5-diagnose | grep -i -E 'wetype|ibus|qt_im|xmodifiers'
```

## 常见问题

### 1. 输入法列表中没有 WeTypeX，或升级后未生效

确认以下文件已安装并重启 Fcitx5：

- `/usr/lib64/fcitx5/wetypex.so`
- `/usr/share/fcitx5/addon/wetypex.conf`
- `/usr/share/fcitx5/inputmethod/wetypex.conf`

执行 `fcitx5 -r -d` 后在 `fcitx5-configtool` 中添加 **WeTypeX**。

### 2. `setup --check --transport` 失败

- **`missing_runtime` 非空**：运行 `fcitx5-wetypex-setup --download --accept-upstream-license` 或 `--archive /path/to/WeType_3.0.3_697.zip --accept-upstream-license` 重新准备运行时。
- **`execution_ready` 为 `false`**：本精简版仅支持 x86-64 原生执行，需要 CPU 支持 AVX 且具备 AES-NI 或 AVX2。
- **`libcurl bridge lacks WS/WSS support`**：确认使用默认 `-DWETYPE_BUNDLED_CURL=ON` 编译，或系统 `libcurl >= 8.9` 启用了 WebSocket。
- **`bubblewrap (bwrap) is not installed`**：安装 `bubblewrap` 软件包。

### 3. 没有云候选

1. 确认 `fcitx5-configtool` 中“单机模式”关闭、“输入时云候选”开启。
2. 检查 `~/.local/share/fcitx5-wetypex/account/identity.json` 是否存在；未初始化时先执行一次 `fcitx5-wetypex-account group-info` 或完成配对。
3. 查看网络日志：`~/.local/share/fcitx5-wetypex/account/last-network.log`。

### 4. `fcitx5-wetypex-hotword` 提示无法连接输入核心

该工具通过 `~/.local/share/fcitx5-wetypex/state/control.sock` 连接正在运行的后端进程。请确认 Fcitx5 已启动且 `wetypex-engine-host` 进程存活：

```bash
ps -ef | grep wetypex-engine-host | grep -v grep
```

### 5. 跨设备剪贴板不工作

1. 确认已完成配对且 `device_clipboard_sync` 已开启（或用 `fcitx5-wetypex-account group-info` 核对 `func_switch` 包含 `0x1`）。
2. 确认 `fcitx5-wetypex-syncd` 进程正在运行，且 `wl-clipboard` 与 `fcitx5-wetypex-clipboard-set` 已安装。
3. Wayland 下可单独测试协议探测：`fcitx5-wetypex-clipboard-set --wayland-clipboard-protocols`。

### 6. GNOME Wayland 下 IBus 冲突

若 `fcitx5-diagnose` 提示 `XMODIFIERS=@im=ibus` 或 `QT_IM_MODULE=ibus`，表明桌面仍由 `ibus-daemon` 接管输入框焦点；在未切换环境变量/输入法框架前，`fcitx5-remote -n` 可能返回空字符串。如需在 GNOME Wayland 应用中全面使用 Fcitx5，请切换为 `@im=fcitx` / `QT_IM_MODULE=fcitx` 并停用默认 IBus 会话接管后重新登录。
