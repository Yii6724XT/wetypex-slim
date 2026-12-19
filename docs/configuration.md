# 配置与命令行参考

精简版不再提供独立图形设置窗口，所有输入法选项统一通过 **`fcitx5-configtool`** 管理，并自动同步保存到 `~/.config/fcitx5/wetypex.json`。

## 配置项一览（对应 `fcitx5-configtool`）

### 输入（`Input`）

| 选项 | `wetypex.json` 键 | 默认值 | 说明 |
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

### 外观（`Appearance`）

| 选项 | `wetypex.json` 键 | 默认值 | 说明 |
| --- | --- | --- | --- |
| 每页候选数 | `page_size` | `5` | 范围 `3`–`9` |
| 候选词竖排 | `vertical` | `false` | 横排或竖排候选列表 |
| 拼音显示位置 | `preedit_position` | `"client"` | `"client"`（输入框内）或 `"candidate"`（候选框内） |

候选框字号与主题完全由 Fcitx5 / 桌面主题接管，WeTypeX 不再修改 `classicui.conf`。

### 快捷键（`Shortcuts`）

| 选项 | `wetypex.json` 键 | 默认值 | 说明 |
| --- | --- | --- | --- |
| 使用 Shift 切换中英文 | `shift_switch` | `true` | 单独按下并松开 Shift |
| 使用 Ctrl 切换中英文 | `ctrl_switch` | `false` | 单独按下并松开 Ctrl |
| 中英文切换按键 | `language_switch_keys` | `Shift_L` | 自定义切换键列表 |
| 全半角输入切换 | `half_full_switch` | `false` | 是否启用快捷键 |
| 全半角输入切换按键 | `half_full_keys` | `Shift+space` | 切换全角/半角 |
| 简繁体输入切换 | `traditional_switch` | `false` | 是否启用快捷键 |
| 简繁体输入切换按键 | `traditional_switch_keys` | `Control+Shift+F` | 切换简体/繁体 |

组合输入期间固定支持 `-`/`=`、`[`/`]`、`PageUp`/`PageDown` 翻页，`↑`/`↓`/`←`/`→`/`Home`/`End` 移动光标或候选高亮，`空格`/`1`–`9` 选词，`Enter` 提交原文，`Esc` 取消。

### 跨设备（`Devices`）

| 选项 | `wetypex.json` 键 | 默认值 | 功能位 |
| --- | --- | --- | --- |
| 跨设备复制粘贴 | `device_clipboard_sync` | `false` | `0x1` |
| 个人词库同步 | `device_dictionary_sync` | `false` | `0x4` |
| 常用语同步 | `device_phrase_sync` | `false` | `0x2` |

修改这三个开关后，插件会自动调用 `fcitx5-wetypex-account set-functions` 将新掩码写回官方设备组（前提是已完成配对且未开启单机模式）。

## 本地常用语管理（`fcitx5-wetypex-hotword`）

使用前需确保 Fcitx5 与 WeTypeX 后端正在运行：

```bash
# 查看全部常用语（表格或 JSON）
fcitx5-wetypex-hotword list
fcitx5-wetypex-hotword list --json

# 新增常用语
fcitx5-wetypex-hotword set wxid "my_wechat_id"

# 修改已有常用语（传入 list 输出的 ID）
fcitx5-wetypex-hotword set wxid "new_wechat_id" 1797665696276

# 删除指定 ID 的常用语
fcitx5-wetypex-hotword del 1797665696276
```

## 设备配对与同步 CLI（`fcitx5-wetypex-account`）

1. 生成 6 位匹配码并在手机微信输入法中输入：

   ```bash
   fcitx5-wetypex-account pairing-code
   ```

2. 轮询配对状态，拿到 `bind_id` 后确认绑定：

   ```bash
   fcitx5-wetypex-account pairing-status <6位匹配码>
   fcitx5-wetypex-account confirm-bind <BIND_ID>
   ```

3. 查看设备组与手动触发同步：

   ```bash
   fcitx5-wetypex-account group-info
   fcitx5-wetypex-sync
   ```

4. 其他诊断/管理子命令：

   ```bash
   fcitx5-wetypex-account network-info
   fcitx5-wetypex-account set-functions <GROUP_ID> <MASK>
   fcitx5-wetypex-account send-clipboard <GROUP_ID> <TEXT>
   fcitx5-wetypex-account unbind <UIN>
   ```
