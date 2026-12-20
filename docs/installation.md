# 安装与构建

## 目标环境

Linux x86-64（需 CPU 支持 AVX + AES-NI/AVX2）、Fcitx5 `>= 5.1` 或 IBus、`clang++`/`libc++`、Qt6 `Gui`（仅用于跨设备剪贴板助手 `wetypex-clipboard-set`）、`bwrap`、`wl-clipboard`。

## 容器构建 RPM（Fedora 45 基线，推荐）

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

## 直接编译（宿主机或已安装依赖的环境）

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
