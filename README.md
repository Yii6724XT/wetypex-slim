# WeTypeX-Slim

WeTypeX-Slim 是原始项目 https://github.com/panxuc/fcitx5-wetypex 的精简自维护版本，在 Linux x86-64 上通过 **Fcitx5** 或 **IBus** 使用微信输入法原版输入核心。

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
| 本地常用语 | 原版热词词库，通过 `wetypex hotword` CLI 管理 |
| 账户配对与跨设备同步 | 官方六位匹配码配对、文字与 COS 加密 PNG 剪贴板双向同步、词库/常用语同步 |

## 编译与安装

目标环境：Linux x86-64（需 CPU 支持 AVX + AES-NI/AVX2）、Fcitx5 `>= 5.1` 或 IBus、`clang++`/`libc++`、Qt6 `Gui`（仅用于跨设备剪贴板助手 `wetypex-clipboard-set`）、`bwrap`、`wl-clipboard`。

### 容器构建 RPM（Fedora 45 基线，推荐）

仓库自带 `Containerfile`、`packaging/wetypex-slim.spec` 与容器管理脚本，默认使用 `podman`（也可设置 `CONTAINER_ENGINE=docker`）：

```bash
# 首次运行：构建带全部 BuildRequires 的镜像，创建持久容器并构建 RPM
./packaging/container.sh rpm

# 后续构建：直接复用持久容器与镜像，不再安装依赖
./packaging/container.sh rpm
```

产物输出到 `dist/rpm/`（拆分为主包 `wetypex-slim`、前端包 `fcitx5-wetypex` 与 `ibus-wetypex`，以及对应的 `-debuginfo`、`-debugsource` 和 `.src.rpm`）。按需安装：

```bash
# Fcitx5 用户
sudo dnf install ./dist/rpm/wetypex-slim-*.x86_64.rpm ./dist/rpm/fcitx5-wetypex-*.x86_64.rpm

# IBus 用户
sudo dnf install ./dist/rpm/wetypex-slim-*.x86_64.rpm ./dist/rpm/ibus-wetypex-*.x86_64.rpm
```

常用容器管理命令：

```bash
# 进入持久构建容器（工作目录为挂载的仓库 /workspace）
./packaging/container.sh shell

# 在持久容器内执行任意命令
./packaging/container.sh exec -- rpmbuild --version

# 修改 spec 的 BuildRequires 后重建镜像并重建容器
./packaging/container.sh --refresh-image rpm

# 查看状态 / 停止 / 删除持久容器（保留镜像）
./packaging/container.sh status
./packaging/container.sh stop
./packaging/container.sh reset

# 同时删除持久容器和构建镜像
./packaging/container.sh reset --all
```

持久容器名为 `wetypex-slim-builder`，构建镜像为 `localhost/wetypex-slim-builder:fedora45`。RPM 规范文件会校验 `CMakeLists.txt` 与 `packaging/wetypex-slim.spec` 中的版本号一致；升级版本时请同步修改两处。

### 直接编译（宿主机或已安装依赖的环境）

以 Fedora 为例安装依赖：

```bash
pkexec dnf install -y gcc gcc-c++ make cmake clang \
  fcitx5-devel ibus-devel glib2-devel json-c-devel libcurl-devel \
  libcxx-devel qt6-qtbase-devel wayland-devel
```

配置、编译与安装（直接链接系统支持 WS/WSS 的 `libcurl >= 8.9`，可通过 `-DENABLE_FCITX5=OFF` 或 `-DENABLE_IBUS=OFF` 按需只构建单一前端）：

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build --parallel
pkexec cmake --install build
```

## 首次设置

以日常使用输入法的普通用户身份执行（不要提权）：

```bash
# 1. 下载并准备官方 x86-64 运行时
wetypex runtime install --download --accept-upstream-license
# 离线环境可改为：
# wetypex runtime install --archive /path/to/WeType.zip --accept-upstream-license

# 2. 校验原版核心与传输桥
wetypex runtime check --transport
```

输出显示核心输入校验与传输桥均通过即准备完成。随后按所选前端启用：

- **Fcitx5**：执行 `fcitx5 -r -d`，再打开 `fcitx5-configtool` 将 **WeTypeX** 添加到当前输入法列表并保存。
- **IBus**：执行 `ibus write-cache` 并重启 IBus/重新登录会话，在系统设置中添加 **WeTypeX**（`zh_CN`）。

注意：Fcitx5 与 IBus 共用同一个 `backend.lock` 排他锁，请勿同时运行两个前端。

## 日常快捷键

| 按键 | 作用 |
| --- | --- |
| `Shift`（左/右） | 默认中英文切换按键（可在配置中自定义 `language_switch_keys`） |
| `-` / `=`、`[` / `]`、`PageUp` / `PageDown` | 组合输入时上下翻页 |
| `↑` / `↓`、`←` / `→`、`Home` / `End` | 候选高亮与组合内光标移动 |
| `空格` / `1`–`9` / 鼠标点击 | 选词上屏 |
| `Enter` / `Esc` | 提交原始编码 / 取消组合 |
| `Shift + Space` | 全半角切换（默认关闭，可在 `fcitx5-configtool` 或 `wetypex` TUI 开启） |
| `Ctrl + Shift + F` | 简繁体切换（默认关闭，可在 `fcitx5-configtool` 或 `wetypex` TUI 开启） |

## 常用命令

```bash
# 无参数运行：打开交互式中文管理 TUI（设置 / 常用语 / 账户同步 / 状态与运行时）
wetypex

# 配置读写（支持 --json，保存后自动通知 Fcitx5 重载；IBus 端自动监听热重载）
wetypex config list
wetypex config get page_size
wetypex config set page_size 7

# 总览（所有查询/操作命令均支持 --json）
wetypex status

# 运行时管理
wetypex runtime status
wetypex runtime check --transport

# 本地常用语（需输入法后端已运行）
wetypex hotword list
wetypex hotword set <输入码> <常用语内容> [ID]
wetypex hotword del <ID>

# 网络诊断、交互式配对与跨设备同步
wetypex account network
wetypex account pair
wetypex account status
wetypex account features --clipboard on --phrase on --dict on
wetypex account send "要同步的文本"
wetypex sync
```

## 数据目录

| 内容 | 默认位置 |
| --- | --- |
| 原版运行时 | `~/.local/share/wetypex-slim/runtime` |
| 账户身份与原版业务状态 | `~/.local/share/wetypex-slim/account` |
| 用户词库、常用语与同步状态 | `~/.local/share/wetypex-slim/state` |
| WeTypeX-Slim 配置 | `~/.config/wetypex-slim/config.json` |

## 文档

完整文档目录见 [docs/README.md](docs/README.md)。

## 许可

WeTypeX-Slim 自有适配代码使用 [MIT License](LICENSE)。`libkqueue` 保留其上游许可，网络传输使用系统 `libcurl`。微信输入法原版程序、词典、服务和商标归各自权利人所有；详见 [NOTICE](NOTICE)。
