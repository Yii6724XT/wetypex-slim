# WeTypeX-Slim

[fcitx5-wetypex](https://github.com/panxuc/fcitx5-wetypex) 的精简自维护版本，在 Linux x86-64 上通过 **Fcitx5** 或 **IBus** 使用微信输入法原版输入核心。

本项目面向个人日常使用，保持精简和低维护成本：保留全拼输入、云候选、本地常用语与跨设备同步，不包含双拼/五笔、AI、语音、隔空传送等附加功能。更多能力说明见[使用说明](docs/usage.md)。

> [!IMPORTANT]
> 本项目为非官方第三方开源兼容层，仅供个人学习交流使用；不包含、不分发任何微信输入法专有二进制或资源。原版运行时需自行从官方下载服务获取并遵守其使用条款；开启云候选或跨设备同步时会访问官方服务，单机模式可完全离线运行。

## 快速开始

构建并安装（Fedora 45 容器 RPM 流程）：

```bash
./packaging/container.sh rpm
sudo dnf install ./dist/rpm/wetypex-slim-*.x86_64.rpm ./dist/rpm/fcitx5-wetypex-*.x86_64.rpm
# IBus 用户将上一行替换为：
# sudo dnf install ./dist/rpm/wetypex-slim-*.x86_64.rpm ./dist/rpm/ibus-wetypex-*.x86_64.rpm
```

以普通用户准备原版运行时：

```bash
wetypex runtime install --download --accept-upstream-license
wetypex runtime check --transport
```

随后重启 Fcitx5 或在 IBus 中启用 **WeTypeX**。完整步骤见[安装与构建](docs/installation.md)。

## 文档

- [安装与构建](docs/installation.md)
- [使用说明](docs/usage.md)
- [配置与命令行参考](docs/configuration.md)
- [架构说明](docs/architecture.md)
- [故障排查](docs/troubleshooting.md)
- [完整文档目录](docs/README.md)

## 许可

WeTypeX-Slim 自有适配代码使用 [MIT License](LICENSE)。`libkqueue` 保留其上游许可，网络传输使用系统 `libcurl`。微信输入法原版程序、词典、服务和商标归各自权利人所有；详见 [NOTICE](NOTICE)。
