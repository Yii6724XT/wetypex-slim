# 架构说明

WeTypeX 在原生 Linux x86-64 进程中加载微信输入法 macOS 版的 C/C++ 输入与业务核心，通过共享前端层（`wetypex-frontend`）同时支持 **Fcitx5** 与 **IBus** 接入桌面输入。无需 Wine 或虚拟机。

## 组件清单

### 二进制与动态库

| 文件 | 安装位置 | 职责 |
| --- | --- | --- |
| `wetypex.so` | `/usr/lib64/fcitx5/` | Fcitx5 5.1+（C++20）输入法插件（`fcitx5-wetypex` 包），链接 `wetypex-frontend` |
| `ibus-engine-wetypex` | `/usr/libexec/` | IBus 输入法引擎进程（`ibus-wetypex` 包），链接 `wetypex-frontend` |
| `libwetypex-frontend.a` | 构建期静态库 | `src/frontend/` 框架无关公共层：配置、标点、快捷键解析、会话状态机与后端 IPC 客户端 |
| `wetypex-engine-host` | `/usr/lib64/wetypex-slim/` | Mach-O 加载器与 Darwin ABI 兼容宿主（线程、文件、时间、locale、CoreFoundation、libc++ 异常 ABI） |
| `libkqueue.so` | `/usr/lib64/wetypex-slim/` | 为原版映像导出的 `_kqueue` / `_kevent` 提供 Linux 实现 |
| `locale.so` | `/usr/lib64/wetypex-slim/` | 使用 `clang++ -stdlib=libc++` 构建的区域设置桥 |
| `wcwss_bridge.so` | `/usr/lib64/wetypex-slim/` | 将原版网络调用桥接到 Linux TLS/WebSocket（动态链接系统 `libcurl >= 8.9`） |
| `wetypex-clipboard-set` | `/usr/lib64/wetypex-slim/` | 跨设备剪贴板读写与 Wayland data-control 协议探测（仅依赖 `Qt6::Gui` 与 `wayland-client`） |

### 命令行与辅助组件

| 命令 / 脚本 | 安装位置 | 职责 |
| --- | --- | --- |
| `wetypex` | `/usr/bin/` | 统一中文管理入口：无参数在终端打开 `curses` TUI，带子命令提供 `config` / `status` / `runtime` / `account` / `sync` / `hotword`（支持 `--json`） |
| `wetypex-backend` | `/usr/lib64/wetypex-slim/` | 校验锁并 `exec` 到 Bubblewrap 沙箱中的持久输入核心（`wetypex-engine-host /input serve`） |
| `wetypex-syncd` | `/usr/lib64/wetypex-slim/` | 跨设备文字与 PNG 图片剪贴板双向同步守护进程 |
| `wetypex_cli/` | `/usr/share/wetypex-slim/` | 纯 Python 标准库核心包（`paths` / `ipc` / `account` / `runtime` / `backend` / `clipboard_cos` / `clipboard_io` / `syncd` / `config` / `ui` / `tui` / `cli`） |

## 进程与数据流

```text
应用程序
  │ Fcitx5 InputContext  或  IBus Engine
  ▼
wetypex.so (fcitx5-wetypex) / ibus-engine-wetypex (ibus-wetypex)
  └── 共享静态库 wetypex-frontend (src/frontend/)
        按键解析、标点、会话状态机、候选分页、预编辑、BackendClient
  │ 私有 socketpair (JSON 行)
  ▼
bwrap 沙箱 ─────────────── wetypex-engine-host (/input serve)
  ├── 单机模式：--unshare-net
  └── 联网模式：携带 identity.json 设备身份与设备组状态
  ▲
  │ control.sock (同用户 Unix socket，仅允许 hotword_list / hotword_set / group_sync)
  ├── wetypex hotword
  └── wetypex sync
```

- 每个上下文（Fcitx5 `InputContext` 或 IBus `WeTypeIBusEngine`）绑定独立的 `frontend::SessionState`（`session`、`epoch`、`seq`、`revision`、`update_id`）。
- 选词与组合提交在等待后端响应期间保留面板状态，避免 Wayland 下候选框闪动。
- 密码输入框（Fcitx5 `CapabilityFlag::Password` / IBus `IBUS_INPUT_PURPOSE_PASSWORD`、`PIN`）默认直接绕过后端，可通过 `password_protection` 开关关闭该保护。
- RPM 拆分为三个包：`wetypex-slim`（主包，含核心后端、桥接库、CLI/TUI 与共享图标）、`fcitx5-wetypex` 与 `ibus-wetypex`（各自依赖主包及对应框架库，并通过 `Supplements` 自动匹配）。

## 运行时与沙箱

- 只使用单份官方 macOS x86-64 ZIP（当前固定版本与清单位于 `/usr/share/wetypex-slim/runtime-profiles.json`），校验压缩包、主程序、x86-64 Mach-O 切片与全部词典的 SHA-256。
- 原版核心在 `bwrap` 中以只读方式绑定 `/usr`、`/lib64`、运行库目录和 `/input`，仅允许写入各自状态目录（权限 `0700` / `0600`）。
- 本机原生执行要求 CPU 支持 AVX 且具备 AES-NI 或 AVX2。

## 跨设备同步

设备组功能位：

| 位 | 功能 |
| --- | --- |
| `0x1` | 跨设备剪贴板（文字与 PNG 图片，支持 COS 加密上传与内联回退） |
| `0x2` | 常用语同步（由原版核心执行） |
| `0x4` | 个人词库同步（由原版核心执行） |

Wayland 下 `wetypex-syncd` 先调用 `wetypex-clipboard-set --wayland-clipboard-protocols` 探测合成器支持情况：支持 data-control 协议且 `wl-clipboard` 兼容时走原生 Wayland，否则通过 Qt 无窗口方式静默读写。
