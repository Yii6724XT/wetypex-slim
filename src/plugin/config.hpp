#pragma once

#include <fcitx-config/configuration.h>
#include <fcitx-config/enum.h>
#include <fcitx-config/option.h>
#include <fcitx-utils/key.h>

namespace wetype_config {
using namespace fcitx;

enum class DefaultLanguage { Chinese, English };
FCITX_CONFIG_ENUM_NAME(DefaultLanguage, "中文", "英文")
enum class PreeditPosition { Client, Candidate };
FCITX_CONFIG_ENUM_NAME(PreeditPosition, "输入框内", "候选框内")

FCITX_CONFIGURATION(
    InputConfig,
    Option<bool> smartInput{this, "SmartInput", "智能拼写", true};
    Option<bool> emojiRecommend{this, "EmojiRecommend", "表情和颜文字推荐", true};
    Option<bool> normalEmoji{this, "NormalEmoji", "Emoji 推荐", true};
    Option<bool> kaomoji{this, "Kaomoji", "颜文字推荐", true};
    Option<bool> symbolEmoji{this, "SymbolEmoji", "符号表情推荐", true};
    Option<bool> chinesePunctuation{this, "ChinesePunctuation", "中文模式默认使用中文标点", true};
    Option<DefaultLanguage> defaultLanguage{
        this, "DefaultLanguage", "默认输入语言", DefaultLanguage::Chinese};
    Option<bool> fuzzyNl{this, "FuzzyNl", "模糊拼音 n/l", false};
    Option<bool> fuzzyRl{this, "FuzzyRl", "模糊拼音 r/l", false};
    Option<bool> fuzzyHf{this, "FuzzyHf", "模糊拼音 h/f", false};
    Option<bool> fuzzyGk{this, "FuzzyGk", "模糊拼音 g/k", false};
    Option<bool> fuzzyAnAng{this, "FuzzyAnAng", "模糊拼音 an/ang", false};
    Option<bool> fuzzyIanIang{this, "FuzzyIanIang", "模糊拼音 ian/iang", false};
    Option<bool> fuzzyUanUang{this, "FuzzyUanUang", "模糊拼音 uan/uang", false};
    Option<bool> fuzzyCCh{this, "FuzzyCCh", "模糊拼音 c/ch", false};
    Option<bool> fuzzySSh{this, "FuzzySSh", "模糊拼音 s/sh", false};
    Option<bool> fuzzyZZh{this, "FuzzyZZh", "模糊拼音 z/zh", false};
    Option<bool> fuzzyHuiFei{this, "FuzzyHuiFei", "模糊拼音 hui/fei", false};
    Option<bool> fuzzyEnEng{this, "FuzzyEnEng", "模糊拼音 en/eng", false};
    Option<bool> fuzzyInIng{this, "FuzzyInIng", "模糊拼音 in/ing", false};
    Option<bool> fuzzyOnOng{this, "FuzzyOnOng", "模糊拼音 on/ong", false};
    Option<bool> fuzzyHuangWang{this, "FuzzyHuangWang", "模糊拼音 huang/wang", false};
    Option<bool> fuzzyUnOng{this, "FuzzyUnOng", "模糊拼音 un/ong", false};
    Option<bool> fuzzyUnIong{this, "FuzzyUnIong", "模糊拼音 un/iong", false};
    Option<bool> fuzzyAnAi{this, "FuzzyAnAi", "模糊拼音 an/ai", false};
    Option<bool> fuzzyEngOng{this, "FuzzyEngOng", "模糊拼音 eng/ong", false};
    Option<bool> cloudCandidates{this, "CloudCandidates", "输入时云候选", true};
    Option<bool> standalone{this, "Standalone", "单机模式", false};)

FCITX_CONFIGURATION(
    AppearanceConfig,
    Option<int, IntConstrain> pageSize{this, "PageSize", "每页候选数", 5,
                                       IntConstrain(3, 9)};
    Option<bool> vertical{this, "Vertical", "候选词竖排", false};
    Option<PreeditPosition> preeditPosition{
        this, "PreeditPosition", "拼音显示位置", PreeditPosition::Client};)

FCITX_CONFIGURATION(
    ShortcutConfig,
    Option<bool> shiftSwitch{this, "ShiftSwitch", "使用 Shift 切换中英文", true};
    Option<bool> ctrlSwitch{this, "CtrlSwitch", "使用 Ctrl 切换中英文", false};
    KeyListOption languageSwitchKeys{
        this,
        "LanguageSwitchKeys",
        "中英文切换按键",
        {Key("Shift_L")},
        KeyListConstrain({KeyConstrainFlag::AllowModifierLess,
                          KeyConstrainFlag::AllowModifierOnly})};
    Option<bool> halfFull{this, "HalfFull", "全半角输入切换", false};
    KeyListOption halfFullKeys{
        this,
        "HalfFullKeys",
        "全半角输入切换按键",
        {Key("Shift+space")},
        KeyListConstrain({KeyConstrainFlag::AllowModifierLess})};
    Option<bool> traditionalSwitch{this, "TraditionalSwitch", "简繁体输入切换", false};
    KeyListOption traditionalSwitchKeys{
        this,
        "TraditionalSwitchKeys",
        "简繁体输入切换按键",
        {Key("Control+Shift+F")},
        KeyListConstrain({KeyConstrainFlag::AllowModifierLess})};)

FCITX_CONFIGURATION(
    DeviceConfig,
    Option<bool> clipboardSync{this, "ClipboardSync", "跨设备复制粘贴", false};
    Option<bool> dictionarySync{this, "DictionarySync", "个人词库同步", false};
    Option<bool> phraseSync{this, "PhraseSync", "常用语同步", false};)

FCITX_CONFIGURATION(
    WeTypeConfig,
    Option<InputConfig> input{this, "Input", "输入"};
    Option<AppearanceConfig> appearance{this, "Appearance", "外观"};
    Option<ShortcutConfig> shortcuts{this, "Shortcuts", "快捷键"};
    Option<DeviceConfig> devices{this, "Devices", "跨设备"};)

} // namespace wetype_config
