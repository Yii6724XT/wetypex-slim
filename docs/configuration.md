# 配置与命令行参考

WeTypeX-Slim 不提供独立图形设置窗口，所有输入法选项统一通过 **`fcitx5-configtool`** 或交互式终端面板（直接运行 **`wetypex`**，或 `wetypex tui` / `wetypex config`）管理，并自动同步保存到 `~/.config/wetypex-slim/config.json`。

## 配置项一览（对应 `fcitx5-configtool`）

### 输入（`Input`）

| 选项 | `config.json` 键 | 默认值 | 说明 |
| --- | --- | --- | --- |
| 智能拼写 | `smart_input` | `true` | 原版邻键/交换/增漏字纠错 |
| 表情和颜文字推荐 | `emoji_recommend` | `true` | 推荐总开关 |
| Emoji 推荐 | `normal_emoji` | `true` | 普通 Emoji 候选 |
| 颜文字推荐 | `kaomoji` | `true` | 颜文字候选 |
| 符号表情推荐 | `symbol_emoji` | `true` | 符号表情候选 |
| 中文模式默认使用中文标点 | `chinese_punctuation` | `true` | 关闭后中文模式输出半角英文标点 |
| 默认输入语言 | `default_language` | `"chinese"` | `"chinese"` 或 `"english"` |
| 模糊拼音（19 组） | `fuzzy_*` | `false` | `nl`、`rl`、`hf`、`gk`、`an_ang`、`ian_iang`、`uan_uang`、`c_ch`、`s_sh`、`z_zh`、`hui_fei`、`en_eng`、`in_ing`、`on_ong`、`huang_wang`、`un_ong`、`un_iong`、`an_ai`、`eng_ong` |
| 输入时云候选 | `cloud_candidates` | `true` | 联网且关闭单机模式时启用，云端候选带 `☁` |
| 单机模式 | `standalone` | `false` | 开启后后端在无网络命名空间运行，停止 `syncd` |
| 密码输入框中禁用输入法 | `password_protection` | `true` | 开启后在声明 `CapabilityFlag::Password` 的输入框中绕过原版核心、候选和按键处理；关闭后按普通输入框处理 |

### 外观（`Appearance`）

| 选项 | `config.json` 键 | 默认值 | 说明 |
| --- | --- | --- | --- |
| 每页候选数 | `page_size` | `5` | 范围 `3`–`9` |
| 候选词竖排 | `vertical` | `false` | 横排或竖排候选列表 |
| 拼音显示位置（Fcitx5） | `fcitx5_preedit_position` | `"client"` | `"client"`（输入框内）或 `"candidate"`（候选框内）；`fcitx5-configtool` 仅读写此项 |
| 拼音显示位置（IBus） | `ibus_preedit_position` | `"candidate"` | `"candidate"`（候选框内）或 `"client"`（输入框内）；仅影响 IBus 前端 |

`wetypex` TUI 会自动仅显示当前活跃前端的“拼音显示位置”设置；命令行 `wetypex config get/set/reset preedit_position` 会自动映射到当前活跃前端对应的键名（也支持直接使用 `fcitx5_preedit_position` / `ibus_preedit_position` 显式读写）。若历史配置中存在旧键 `preedit_position`，仅作为 `fcitx5_preedit_position` 的兼容回退，IBus 仍默认使用 `"candidate"`。

候选框字号与主题完全由 Fcitx5 / 桌面主题接管，WeTypeX-Slim 不修改 `classicui.conf`。

### 快捷键（`Shortcuts`）

| 选项 | `config.json` 键 | 默认值 | 说明 |
| --- | --- | --- | --- |
| 中英文切换按键 | `language_switch_keys` | `Shift_L Shift_R` | 自定义切换键列表 |
| 全半角输入切换 | `half_full_switch` | `false` | 是否启用快捷键 |
| 全半角输入切换按键 | `half_full_keys` | `Shift+space` | 切换全角/半角 |
| 简繁体输入切换 | `traditional_switch` | `false` | 是否启用快捷键 |
| 简繁体输入切换按键 | `traditional_switch_keys` | `Control+Shift+F` | 切换简体/繁体 |

组合输入期间固定支持 `-`/`=`、`[`/`]`、`PageUp`/`PageDown` 翻页，`↑`/`↓`/`←`/`→`/`Home`/`End` 移动光标或候选高亮，`空格`/`1`–`9` 选词，`Enter` 提交原文，`Esc` 取消。

### 跨设备功能开关

跨设备复制粘贴、常用语同步和个人词库同步属于设备组服务端状态，不在 `fcitx5-configtool` 中展示或写入本地 `config.json`，请统一通过下方的 `wetypex account features` 查看和修改。

## 本地常用语管理（`wetypex hotword`）

使用前需确保输入法后端正在运行：

```bash
# 查看全部常用语（表格或 JSON）
wetypex hotword list
wetypex hotword list --json

# 新增常用语
wetypex hotword set wxid "my_wechat_id"

# 修改已有常用语（传入 list 输出的 ID）
wetypex hotword set wxid "new_wechat_id" 1797665696276

# 删除指定 ID 的常用语
wetypex hotword del 1797665696276
```

## 设备配对与同步 CLI（`wetypex account` / `wetypex sync`）

所有子命令默认输出中文排版，均可加 `--json` 输出结构化 JSON。

1. 交互式配对（显示 6 位匹配码，自动轮询并在手机确认后完成绑定）：

   ```bash
   wetypex account pair
   ```

2. 查看设备组与已绑定设备：

   ```bash
   wetypex account status
   ```

3. 按名称开关同步项或发送文本到跨设备剪贴板：

   ```bash
   wetypex account features --clipboard on --phrase on --dict on
   wetypex account send "hello"
   wetypex sync
   ```

4. 其他管理与诊断命令：

   ```bash
   wetypex status
   wetypex account network
   wetypex account unbind <UIN>
   ```
