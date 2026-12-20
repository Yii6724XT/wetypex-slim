# 使用说明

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

# 配置读写（支持 --json；Fcitx5 运行中时通知其重载，IBus 端自动监听热重载）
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
