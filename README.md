# WeTypeX（自用精简版）

在 Linux x86-64 上通过 **Fcitx5** 使用微信输入法原版输入核心（`3.0.3.697`）的精简自维护版本。

> [!IMPORTANT]
> 本项目为非官方第三方开源兼容层，仅供个人学习交流使用；不包含、不分发任何微信输入法专有二进制或资源，原版运行时需用户自行从官方下载服务获取并遵守其使用条款。开启云候选或跨设备同步时会访问官方服务，单机模式可完全离线运行。

## 功能概览

| 能力 | 说明 |
| --- | --- |
| 全拼输入 | 原版核心候选、选词、部分选择、退格还原拼音与用户词频 |
| 智能拼写与模糊音 | 邻键/交换/增漏字纠错及 19 组模糊拼音开关 |
| 云候选 | 联网且关闭单机模式时启用，云端新增候选带 `☁` 标记 |
| 日期与时间候选 | 7 种日期（含农历）与 4 种时间格式，支持系统时区 |
| 常规表情与颜文字 | 普通 Emoji、颜文字、符号表情推荐 |
| 简繁与全半角 | 状态栏图标反馈与快捷键切换 |
| 默认中文标点 | 组合中按标点直接“首选候选 + 标点”一次上屏 |
| 本地常用语 | 原版热词词库，通过 `fcitx5-wetypex-hotword` CLI 管理 |
| 账户配对与跨设备同步 | 官方六位匹配码配对、文字与 COS 加密 PNG 剪贴板双向同步、词库/常用语同步 |

**相比上游原版的精简内容**（原上游基线保留在 `archive` 标签，`main` 分支为精简自用版）：

- 移除双拼、五笔、问 AI（`QtWebEngine`）、隔空传送（Flurry/WXP2P）、在线/离线语音（`Rust`/Sherpa/OpenCC）、独立 Qt 设置窗口、V 模式（`LayerShellQt`）、微信专属表情字体（`fontTools`/`Pillow`）、标点自动配对/转换、自动中英空格、英文补全、主题接管、KimPanel 多行网格、自动更新器、版本代热切换、ARM64/QEMU、多发行版打包与 CI。
- 仅依赖**单份 `3.0.3.697` x86-64 官方安装包**，不再需要第二份旧版安装包。

## 编译与安装

目标环境：Linux x86-64（需 CPU 支持 AVX + AES-NI/AVX2）、Fcitx5 `>= 5.1`、`clang++`/`libc++`、Qt6 `Gui`（仅用于跨设备剪贴板助手 `fcitx5-wetypex-clipboard-set`）、`bwrap`、`wl-clipboard`。

以 Fedora 为例安装依赖：

```bash
pkexec dnf install -y gcc gcc-c++ make cmake clang \
  fcitx5-devel libime-devel json-c-devel openssl-devel \
  libcxx-devel qt6-qtbase-devel wayland-devel
```

配置、编译与安装（默认静态编译内置 WebSocket-capable `libcurl`，也可传 `-DWETYPE_BUNDLED_CURL=OFF` 使用系统 `libcurl >= 8.9`）：

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build --parallel
pkexec cmake --install build
```

## 首次设置

以日常使用输入法的普通用户身份执行（不要提权）：

```bash
# 1. 下载并准备 3.0.3.697 x86-64 官方运行时
fcitx5-wetypex-setup --download --accept-upstream-license
# 离线环境可改为：
# fcitx5-wetypex-setup --archive /path/to/WeType_3.0.3_697.zip --accept-upstream-license

# 2. 校验原版核心与传输桥
fcitx5-wetypex-setup --check --transport
```

输出 `core_ready: true` 且 `missing_runtime` 为空即准备完成。随后重启 Fcitx5：

```bash
fcitx5 -r -d
```

打开 `fcitx5-configtool`，将 **WeTypeX** 添加到当前输入法列表并保存。

## 日常快捷键

| 按键 | 作用 |
| --- | --- |
| `Shift` | 单独按下并松开切换中英文（可选改为 `Ctrl`） |
| `-` / `=`、`[` / `]`、`PageUp` / `PageDown` | 组合输入时上下翻页 |
| `↑` / `↓`、`←` / `→`、`Home` / `End` | 候选高亮与组合内光标移动 |
| `空格` / `1`–`9` / 鼠标点击 | 选词上屏 |
| `Enter` / `Esc` | 提交原始编码 / 取消组合 |
| `Shift + Space` | 全半角切换（默认关闭，可在 `fcitx5-configtool` 开启） |
| `Ctrl + Shift + F` | 简繁体切换（默认关闭，可在 `fcitx5-configtool` 开启） |

## 常用命令

```bash
# 运行时管理
fcitx5-wetypex-setup --status
fcitx5-wetypex-setup --check --transport

# 本地常用语（需 Fcitx5 与 WeTypeX 已运行）
fcitx5-wetypex-hotword list
fcitx5-wetypex-hotword set <输入码> <常用语内容> [ID]
fcitx5-wetypex-hotword del <ID>

# 网络诊断、设备配对与跨设备同步
fcitx5-wetypex-account network-info
fcitx5-wetypex-account pairing-code
fcitx5-wetypex-account pairing-status <6位匹配码>
fcitx5-wetypex-account confirm-bind <BIND_ID>
fcitx5-wetypex-account group-info [CURRENT_CLIPBOARD_VERSION]
fcitx5-wetypex-account set-functions <GROUP_ID> <MASK>
fcitx5-wetypex-sync
```

## 数据目录

| 内容 | 默认位置 |
| --- | --- |
| 原版运行时（`3.0.3.697`） | `~/.local/share/fcitx5-wetypex/runtime` |
| 账户身份与原版业务状态 | `~/.local/share/fcitx5-wetypex/account` |
| 用户词库、常用语与同步状态 | `~/.local/share/fcitx5-wetypex/state` |
| WeTypeX 配置 | `~/.config/fcitx5/wetypex.json` |

## 文档

完整文档目录见 [docs/README.md](docs/README.md)。

## 许可

WeTypeX 自有适配代码使用 [MIT License](LICENSE)。`libkqueue` 与 `libcurl` 等第三方组件保留各自的上游许可。微信输入法原版程序、词典、服务和商标归各自权利人所有；详见 [NOTICE](NOTICE)。
