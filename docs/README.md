# WeTypeX-Slim 文档

本目录与 WeTypeX-Slim 当前实现保持一致。项目简介请见 [README.md](../README.md)。

| 主题 | 文档 |
| --- | --- |
| 构建、安装与首次设置 | [安装与构建](installation.md) |
| 功能范围、快捷键、常用命令与数据目录 | [使用说明](usage.md) |
| 组件分工、沙箱隔离与同步数据流 | [架构说明](architecture.md) |
| 配置项、配对同步流程与常用语 CLI | [配置与命令行参考](configuration.md) |
| 日期与时间快捷候选 | [日期、时间候选](date-time-input.md) |
| 启动、核心、联网与 GNOME 排查 | [故障排查](troubleshooting.md) |

## 术语

| 术语 | 含义 |
| --- | --- |
| 适配层 | 本仓库构建并安装到 `/usr` 的开源组件（插件、兼容宿主、传输桥与辅助脚本）。 |
| 原版运行时 | 由 `wetypex runtime install` 从官方 macOS ZIP 校验解包到 `~/.local/share/wetypex-slim/runtime` 的 x86-64 输入核心与词典。 |
| 单机模式 | 配置中的 `standalone` 开关：开启后输入后端在 `--unshare-net` 网络隔离下运行，关闭云候选与跨设备同步。 |
