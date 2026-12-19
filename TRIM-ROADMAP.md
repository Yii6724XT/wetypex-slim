# WeTypeX 自用版剪裁路线

> 目标：在保留完整全拼日常输入体验、原版联网云候选与跨设备同步的前提下，将 WeTypeX 剪裁为轻量、低维护成本、仅需单份官方运行时包（`3.0.3.697`）的自用版本。

---

## 一、保留与裁剪范围

### 保留范围

- **核心输入底座**：
  - 全拼输入、原版候选合并与选词、部分选择与用户词频
  - 默认中文标点、组合中按标点直接“首选候选 + 标点”一次上屏
  - 每页 3–9 项分页与横/竖排布局、输入框/候选框预编辑（不支持内嵌时自动回退）
  - 基础翻页（`-`/`=`、`[`/`]`、PageUp/Down、上下键）与选词（数字/空格/鼠标）
  - 组合内光标移动与退格还原拼音、Enter 提交原文 / Esc 取消
  - 快速输入异步排队与防乱序、密码/敏感字段绕过
  - Wayland 候选框防闪烁（保留选词响应期间的面板状态避免弹窗闪动）
  - 最小 Darwin ABI 宿主（`wetypex-engine-host` + `locale.so`）、持久输入服务、基础 `bwrap` 沙箱
  - 单份 `3.0.3.697` 解包与 SHA-256 校验、Fcitx5 5.1+（C++20）插件
- **原版核心内置能力**：
  - 智能拼写纠错 + 19 组模糊拼音
  - 日期与时间快捷候选（7 种日期含农历 + 4 种时间格式，不含 V 前缀菜单）
  - 简繁切换 + 全半角切换 + 默认中英文启动
  - 本地常用语（纯本地词库与输入码触发；移除独立设置窗口后补轻量命令行管理工具）
  - 常规 Emoji / 颜文字 / 符号表情推荐（不依赖 `2.2.3.657` 旧包与微信客户端识别）
- **原版联网与跨设备同步能力**：
  - 联网能力栈：`wcwss_bridge.so` + 内置/系统 `libcurl` + 匿名设备身份 `identity.json` + `business_services.hpp` + `bwrap` 联网模式
  - 云候选：`☁` 标记、候选修订快照、异步推送/轮询
  - 账户配对与跨设备同步：六位匹配码配对、设备组与功能开关、跨设备文字与 COS 加密 PNG 剪贴板同步、`syncd` + `fcitx5-wetypex-clipboard-set`、词库与常用语同步、`fcitx5-wetypex-account` 配对/同步子命令

### 裁剪范围

- 双拼输入（全部 7 种方案及 `;`=`ing`）
- 五笔输入（86/98/新世纪、五笔拼音混输、唯一上屏、顶字上屏、通配符）
- 问 AI（`=` 触发、独立问答窗口、`QtWebEngine`、`llm-service`）
- 隔空传送（二维码、Flurry 局域网、WXP2P、主动邀请、传输窗口）
- 语音输入全套（原版在线语音、Rust 本地离线语音、Sherpa-ONNX 可选模型、`WETYPE_VOICE_PAD` 全局快捷键语音）
- 独立图形设置窗口 `fcitx5-wetypex-settings` 与 `libwetypexconfig.so`（统一改用 `fcitx5-configtool` + JSON 配置）
- V 模式全套（计算器、本地剪贴板历史、符号库、独立快捷栏窗口、`LayerShellQt`）
- 微信客户端专属表情识别与 `sbix` 原图彩色字体
- 标点高级增强包（`Ctrl+.` 临时切换/记住、32 键自定义、`/` 转 `、`、数字后符号自动转换、括号/引号自动配对）
- 自动添加中英文/数字空格
- 英文单词补全（`en_dict.fscd` / `spell`）
- 高级选词与翻页快捷键（`;`/`'` 与左右 Ctrl 选第 2/3 位、`[]` 以词定字、`,`/`.` 与 Tab 翻页、自定义按键）
- 候选框视觉接管与内置主题（不再改写 `classicui.conf`，完全交给桌面主题 / Fcitx5 管理）
- GNOME KimPanel 多行候选网格（`CandidateGridSelection` D-Bus 扩展）
- 适配层自动更新器 `fcitx5-wetypex-update`
- 复杂运行时版本代管理（热切换、快照、回退、2.2.3 迁移、硬链接去重、后台日志）
- 跨架构与旧硬件兼容（ARM64 私有 libc++、QEMU 回退、OpenSSL 1.1 静态构建）
- 冗余桌面与旧框架兼容代码（由自动配对与英文补全引发的跨桌面虚拟键盘光标回放状态机、GNOME IBus / KDE KWin 专项补丁、Hyprland 窗口规则与定位、Qt5 与旧版 Fcitx 5.0.14 兼容代码）
- 多发行版打包、Flatpak、Nix 与 CI / 上游发布机器人

---

## 二、剪裁前后对比

| 维度 | 剪裁前（上游原版） | 剪裁后（自用版） |
| --- | --- | --- |
| 代码体量（估算） | ~39,500 行 | **~7,000–8,500 行（减少约 78%）** |
| 官方运行时安装包 | 2 份（`3.0.3.697` + `2.2.3.657`，~608 MiB） | **仅 1 份 `3.0.3.697`（~320 MiB）** |
| 编译/运行依赖 | Qt6（含 WebEngine/Svg/DBus/Widgets）、Qt5、LayerShellQt、Rust、Fontconfig、OpenCC、fontTools、Pillow、PipeWire/FFmpeg、Fcitx5 Clipboard/Spell/DBus 模块 | **全部移除**；仅保留 `Fcitx5Core(≥5.1)`、`LibIMEPinyin`、`json-c`、`OpenSSL`、`clang++/libc++`、`Qt6::Gui`、`wayland-client`、`bwrap`、`wl-clipboard` |
| 产物目标 | 13 个二进制/库 + 8 个脚本 + 主题/图标/配置插件 | **5 个二进制/库**（`wetypex.so`、`wetypex-engine-host`、`locale.so`、`wcwss_bridge.so`、`fcitx5-wetypex-clipboard-set`，外加按需验证的 `libkqueue.so`）+ **6 个脚本**（`backend`、`account`、`sync`、`syncd`、`setup`、`hotword`） |
| 配置与管理入口 | 自绘 8 页 Qt 设置窗口 + `fcitx5-configtool` | **`fcitx5-configtool` 原生配置** + `fcitx5-wetypex-account`（配对/同步 CLI）+ 新增 `fcitx5-wetypex-hotword`（本地常用语 CLI） |

> **关键依赖保留说明**：
> - `LibIME::Pinyin` 仍需保留：`wetype.cpp` 中的 `formatPinyinPreedit` 用它给等待核心回复前的原始拼音分词。
> - `Qt6::Gui`（轻量，无 Widgets/WebEngine）保留给 `fcitx5-wetypex-clipboard-set`（157 行），支撑跨设备 PNG 图片同步与无 `wlr-data-control` 环境下的静默剪贴板读写。

---

## 三、分阶段实施路线

### Phase 0：建立本地 Git 基线（安全保护）

- 当前目录尚未初始化 Git 仓库。动手前先执行 `git init`，将未改动的原始代码提交到 `main` 分支（确保 `.gitignore` 排除 `build/`），再创建并切换到 `trim` 分支。
- 后续每个 Phase 单独提交一个 commit，确保随时可对比与回退。

### Phase 1：清理工程外围与废弃基础设施

移除自动更新器、跨架构/旧 OpenSSL 构建脚本、Hyprland/主题/设置桌面入口、多发行版打包与 CI/发布自动化：

- 删除目录/文件：
  - `packaging/`、`nix/`、`flake.nix`、`flake.lock`、`.github/`、`.dockerignore`、`.markdownlint-cli2.jsonc`
  - `tools/package_release.py`、`tools/publish_release.py`、`tools/update_upstream.py`
  - `scripts/fcitx5-wetypex-update.sh.in`、`scripts/flatpak_sandbox.py`
  - `data/hyprland.lua`、`data/themes/`、`data/wayland/`、`data/fcitx5-wetypex-settings.desktop`
  - `cmake/BundledOpenSSL.cmake`、`cmake/DarwinLibcxx.cmake`、`cmake/TargetSysroot.cmake`

### Phase 2：移除独立大型子系统源码与资源

移除问 AI、隔空传送、独立设置窗口、语音输入、V 模式、英文补全、微信表情字体、主题接管、标点自定义与 ARM64 辅助代码：

- 删除源码：
  - `src/ai/`、`src/transfer/`、`src/settings/`、`src/configui/`
  - `src/localvoice/`、`src/sherpavoice/`、`src/vmode.cpp`、`src/voice_pad_overlay.cpp`、`src/voice_pad_wayland.c`
  - `src/backend/native_voice.hpp`、`src/backend/darwin_arm64.hpp`
  - `src/plugin/english_dictionary.hpp`、`src/plugin/wechat_emoji.hpp`
  - `src/common/appearance.hpp`、`src/common/punctuation_override.hpp`、`src/common/qt_helpers.hpp`、`src/common/wechat_emoticons.hpp`
- 删除脚本、数据与 CMake 子模块：
  - `scripts/fcitx5-wetypex-ai.sh.in`、`scripts/fcitx5-wetypex-voice.sh.in`、`scripts/voice_stream.py`、`scripts/local_voice.py`、`scripts/optional_voice.py`、`scripts/wechat_emoticons.py`、`scripts/wetypex-voice-pad`、`scripts/wetypex-voice-overlay.c`
  - `data/wetypex-symbols.json`、`data/wechat-emoticons.json`、`data/local-voice-model.json`、`data/optional-voice-models.json`、`data/wetypex-voice-pad.service.in`
  - `cmake/LocalVoice.cmake`、`cmake/VoiceProtocol.cmake`

### Phase 3：精简后端宿主、业务服务与 CLI 脚本

- **`src/backend/macos_host.cpp`**（4,246 行 → 约 2,600 行）：
  - 移除 Flurry / WXP2P 全部类与服务模式（约 800 行）、`voice-service` / `llm-service` / `module-*` 模式、ARM64 分支、QEMU 兼容检测与启动逻辑、五笔三套词典切换逻辑。
  - **必查项**：检查 `3.0.3.697` 原版 `engine` 是否导入 `_kqueue` / `_kevent`；若无引用则同步移除 `libkqueue` 依赖，否则保留。
- **`src/backend/business_services.hpp`**（1,107 行 → 约 700 行）：
  - 移除 `WETYPE_VOICE_FILE`、`WETYPE_P2P_*`、`WETYPE_PENDING_FILE_INVITE`、`run_llm_service`。
  - 保留联网、配对与跨设备同步全部操作：设备身份、`pairing-code`、`pairing-status`、`confirm-bind`、`group-info`、`set-functions`、`send-clipboard`、`send-image`、`send-image-cos`、`apply-cos-token`、`unbind`。
- **`src/backend/service.hpp`**（998 行 → 约 750 行）：
  - 移除双拼/五笔配置与行为逻辑、V 计算器路径、微信专属大表情过滤、QEMU 预热。
  - 保留：全拼、智能拼写、19 组模糊音、日期时间候选、简繁/全半角、本地常用语（`hotword_list`/`hotword_set`）、常规 Emoji/颜文字/符号表情、云候选异步推送、设备组同步（`group_sync`）。
- **`scripts/fcitx5-wetypex-account.sh.in`**：移除 `voice-file`、`p2p-*`、`pending-file-invite`，保留其余配对、同步和诊断子命令。
- **新增轻量常用语 CLI `fcitx5-wetypex-hotword`**（约 70 行 Python）：复用 `scripts/group_sync.py` 相同的 `control.sock` 协议，提供 `list` / `set <输入码> <内容>` / `del <输入码>` 子命令，弥补移除独立图形设置窗口后的本地常用语维护入口。
- **`scripts/fcitx5-wetypex-syncd.sh.in` 与 `scripts/fcitx5-wetypex-sync.sh.in`**：保留跨设备剪贴板、词库和常用语同步逻辑，仅清理对已删组件（如 `runtime-lease.sh`）的引用。

### Phase 4：精简 Fcitx5 输入法插件（减负最大的一步）

- **`src/plugin/config.hpp`**（260 行 → 约 90 行）：
  - 仅保留目标配置项：智能拼写、19 组模糊音、常规 Emoji/颜文字/符号表情、默认中文标点、默认语言、云候选、单机模式、每页候选数（3–9）、横竖排、拼音显示位置、Shift/Ctrl 中英切换、全半角/简繁切换、跨设备三开关（剪贴板/词库/常用语）。
  - 移除 `ExternalOption settings` 及已裁模块配置项；保留项直接通过 `fcitx5-configtool` 读写并同步至 `~/.config/fcitx5/wetypex.json`。
- **`src/plugin/wetype.cpp`**（5,946 行 → 预计 ~1,800–2,200 行）：
  - 整块移除：
    - KimPanel 多行候选网格
    - V 模式与本地剪贴板历史
    - 语音状态机与快捷键
    - 问 AI
    - 英文单词补全
    - 标点高级增强（自动配对、数字后自动转换、自定义标点、`Ctrl+.` 临时切换）
    - 自动添加中英文/数字空格
    - 候选框视觉接管（`classicui.conf` 主题字号同步与长候选截断）
    - 高级选词/翻页快捷键与以词定字
    - 双拼/五笔前端分支
    - 由自动配对和英文补全引发的跨桌面虚拟键盘光标回放状态机（GNOME IBus / KDE KWin 专项补丁，约 500 行）
    - Fcitx 5.0.14 旧框架兼容探测
    - 运行时热更新轮询与自动更新器调用
  - 保留：核心输入底座、智能拼写与模糊音、日期时间候选、简繁/全半角、本地常用语、常规 Emoji/颜文字、联网后端通信与 `syncd` 启停、组合中按标点合并提交、Wayland 候选框防闪烁、状态图标。

### Phase 5：重构单包极简运行时准备工具

- 删除 `scripts/runtime_manager.py`（1,171 行）与 `scripts/runtime_lease.sh.in`。
- 精简 `data/runtime-profiles.json`：仅保留 `3.0.3.697` x86-64 条目，移除 `2.2.3.657` 旧包及历史版本档案。
- 将 `scripts/setup_runtime.py` + `scripts/runtime_catalog.py` 合并精简为一个约 250 行的 `setup_runtime.py`（保留 `tools/prepare_macos_runtime.py` 的 Mach-O 解包与重定位逻辑），支持：
  - `--download --accept-upstream-license`
  - `--archive <本地ZIP>`
  - `--check [--transport]`
  - `--status`
- 兼容现有 `~/.local/share/fcitx5-wetypex/runtime` 目录，无需重新下载或丢失已有用户数据。

### Phase 6：重写精简版 `CMakeLists.txt`、清理旧安装并全链路验证

- 重写 `CMakeLists.txt`（326 行 → 约 100 行），移除所有已裁目标与重型依赖；保留 `WETYPE_BUNDLED_CURL`（默认静态编译支持 WS/WSS 的 libcurl，也支持 `-DWETYPE_BUNDLED_CURL=OFF` 使用系统 `libcurl`）。
- 使用 `pkexec` 清理先前完整版留在 `/usr` 下的已裁文件：
  - `/usr/bin/fcitx5-wetypex-{settings,ai,ai-viewer,transfer,voice,vmode,update}`
  - `/usr/lib64/fcitx5/qt6/libwetypexconfig.so`（及旧的 Qt5 插件如存在）
  - `/usr/lib64/fcitx5-wetypex/wetypex-{local,sherpa}-voice`
  - `/usr/share/fcitx5/themes/wetypex-{dark,light}`、`/usr/share/fcitx5-wetypex/hyprland.lua` 等旧数据文件
- 安装精简版后执行**端到端回归验收**：
  1. 全新 `build/` 目录 CMake 配置与编译 0 报错；
  2. `fcitx5-wetypex-setup --check --transport` 通过（`core_ready: true`）；
  3. `fcitx5-wetypex-account network-info` 报告 `execution_ready: true`；
  4. 重启 `fcitx5 -r -d`，确认日志显示 `Loaded addon wetypex`，`fcitx5-remote -n` 返回 `wetypex`；
  5. 验证全拼候选、模糊音/智能拼写、日期时间候选、`fcitx5-wetypex-hotword` 增删查；
  6. 确认 `fcitx5-configtool` 正常显示并保存精简后的配置页。

---

## 四、动手前待确认事项

1. **本地 Git 管理**：是否同意先 `git init` 把原版提交到 `main`，再在 `trim` 分支上分阶段实施剪裁？
2. **保留 `Qt6::Gui` 用于跨设备剪贴板**：确认保留 157 行的 `src/clipboard/main.cpp`（仅依赖轻量 `Qt6::Gui`）以支撑跨设备 PNG 图片同步与静默剪贴板读写。
