# 故障排查

## 快速自检

```bash
wetypex status
wetypex runtime check --transport
wetypex account network
fcitx5-diagnose | grep -i -E 'wetype|ibus|qt_im|xmodifiers'
```

## 常见问题

### 1. 输入法列表中没有 WeTypeX，或升级后未生效

确认以下文件已安装并重启 Fcitx5：

- `/usr/lib64/fcitx5/wetypex.so`
- `/usr/share/fcitx5/addon/wetypex.conf`
- `/usr/share/fcitx5/inputmethod/wetypex.conf`

执行 `fcitx5 -r -d` 后在 `fcitx5-configtool` 中添加 **WeTypeX**。

### 2. `wetypex runtime check --transport` 失败

- **运行时文件缺失**：运行 `wetypex runtime install --download --accept-upstream-license` 或 `--archive /path/to/WeType.zip --accept-upstream-license` 重新准备运行时。
- **CPU 不满足要求**：WeTypeX-Slim 仅支持 x86-64 原生执行，需要 CPU 支持 AVX 且具备 AES-NI 或 AVX2。
- **系统 `libcurl` 缺少 WS/WSS 协议支持**：确认系统 `libcurl >= 8.9` 编译时启用了 WS/WSS 协议支持（可用 `curl --version` 检查 `Protocols`）。
- **未安装 `bubblewrap (bwrap)`**：安装 `bubblewrap` 软件包。
- **核心自检某一步失败**：自检按适配层逐项命名失败原因，可直接对照定位——`未进入就绪状态`（Mach-O 装载 / 符号解析 / Darwin 兼容层）、`测试输入 nihao 未返回候选词`（候选读取布局）、`候选词上屏校验失败`（选词提交布局）、`热词写入/删除校验失败`（常用语结构体布局）、`设备组同步 ABI 校验失败`（核心配置结构偏移）。更换新的原版核心后，先完整跑一遍本命令再恢复日常使用。

### 3. 没有云候选

1. 确认 `fcitx5-configtool` 中“单机模式”关闭、“输入时云候选”开启。
2. 检查 `~/.local/share/wetypex-slim/account/identity.json` 是否存在；未初始化时先执行一次 `wetypex account status` 或 `wetypex account pair`。
3. 查看网络日志：`~/.local/share/wetypex-slim/account/last-network.log`。

### 4. `wetypex hotword` 提示无法连接输入核心

该工具通过 `~/.local/share/wetypex-slim/state/control.sock` 连接正在运行的后端进程。请确认 Fcitx5 已启动且 `wetypex-engine-host` 进程存活：

```bash
ps -ef | grep wetypex-engine-host | grep -v grep
```

### 5. 跨设备剪贴板不工作

1. 确认已完成配对且已开启跨设备剪贴板（用 `wetypex account status` 查看，或运行 `wetypex account features --clipboard on` 开启）。
2. 确认 `wetypex-syncd` 进程正在运行，且 `wl-clipboard` 与 `/usr/lib64/wetypex-slim/wetypex-clipboard-set` 已安装。
3. Wayland 下可单独测试协议探测：`/usr/lib64/wetypex-slim/wetypex-clipboard-set --wayland-clipboard-protocols`。

### 6. GNOME Wayland 下 IBus 冲突

若 `fcitx5-diagnose` 提示 `XMODIFIERS=@im=ibus` 或 `QT_IM_MODULE=ibus`，表明桌面仍由 `ibus-daemon` 接管输入框焦点；在未切换环境变量/输入法框架前，`fcitx5-remote -n` 可能返回空字符串。如需在 GNOME Wayland 应用中全面使用 Fcitx5，请切换为 `@im=fcitx` / `QT_IM_MODULE=fcitx` 并停用默认 IBus 会话接管后重新登录。
