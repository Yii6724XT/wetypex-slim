#include "settings_bridge.hpp"
#include <fcitx-utils/key.h>
#include <string>

namespace wetypex {

namespace {

struct EngineBoolBridge {
  bool frontend::EngineSettings::*settingsMember;
  fcitx::Option<bool> wetype_config::InputConfig::*configMember;
};

constexpr EngineBoolBridge kEngineBoolBridge[] = {
    {&frontend::EngineSettings::cloudCandidates,
     &wetype_config::InputConfig::cloudCandidates},
    {&frontend::EngineSettings::smartInput,
     &wetype_config::InputConfig::smartInput},
    {&frontend::EngineSettings::emojiRecommend,
     &wetype_config::InputConfig::emojiRecommend},
    {&frontend::EngineSettings::normalEmoji,
     &wetype_config::InputConfig::normalEmoji},
    {&frontend::EngineSettings::kaomoji, &wetype_config::InputConfig::kaomoji},
    {&frontend::EngineSettings::symbolEmoji,
     &wetype_config::InputConfig::symbolEmoji},
    {&frontend::EngineSettings::fuzzyNl, &wetype_config::InputConfig::fuzzyNl},
    {&frontend::EngineSettings::fuzzyRl, &wetype_config::InputConfig::fuzzyRl},
    {&frontend::EngineSettings::fuzzyHf, &wetype_config::InputConfig::fuzzyHf},
    {&frontend::EngineSettings::fuzzyGk, &wetype_config::InputConfig::fuzzyGk},
    {&frontend::EngineSettings::fuzzyAnAng,
     &wetype_config::InputConfig::fuzzyAnAng},
    {&frontend::EngineSettings::fuzzyIanIang,
     &wetype_config::InputConfig::fuzzyIanIang},
    {&frontend::EngineSettings::fuzzyUanUang,
     &wetype_config::InputConfig::fuzzyUanUang},
    {&frontend::EngineSettings::fuzzyCCh,
     &wetype_config::InputConfig::fuzzyCCh},
    {&frontend::EngineSettings::fuzzySSh,
     &wetype_config::InputConfig::fuzzySSh},
    {&frontend::EngineSettings::fuzzyZZh,
     &wetype_config::InputConfig::fuzzyZZh},
    {&frontend::EngineSettings::fuzzyHuiFei,
     &wetype_config::InputConfig::fuzzyHuiFei},
    {&frontend::EngineSettings::fuzzyEnEng,
     &wetype_config::InputConfig::fuzzyEnEng},
    {&frontend::EngineSettings::fuzzyInIng,
     &wetype_config::InputConfig::fuzzyInIng},
    {&frontend::EngineSettings::fuzzyOnOng,
     &wetype_config::InputConfig::fuzzyOnOng},
    {&frontend::EngineSettings::fuzzyHuangWang,
     &wetype_config::InputConfig::fuzzyHuangWang},
    {&frontend::EngineSettings::fuzzyUnOng,
     &wetype_config::InputConfig::fuzzyUnOng},
    {&frontend::EngineSettings::fuzzyUnIong,
     &wetype_config::InputConfig::fuzzyUnIong},
    {&frontend::EngineSettings::fuzzyAnAi,
     &wetype_config::InputConfig::fuzzyAnAi},
    {&frontend::EngineSettings::fuzzyEngOng,
     &wetype_config::InputConfig::fuzzyEngOng},
    {&frontend::EngineSettings::standalone,
     &wetype_config::InputConfig::standalone},
};

template <typename OptionType>
void applyKeyList(const std::string &raw, OptionType &option) {
  auto keys = fcitx::Key::keyListFromString(raw);
  for (auto &key : keys)
    key = key.normalize();
  option.setValue(std::move(keys));
}

} // namespace

void applySettingsToFcitxConfig(const frontend::Settings &settings,
                                wetype_config::WeTypeConfig &config) {
  auto *input = config.input.mutableValue();
  for (const auto &bridge : kEngineBoolBridge)
    (input->*bridge.configMember).setValue(
        settings.engine.*bridge.settingsMember);
  input->chinesePunctuation.setValue(settings.chinesePunctuation);
  input->defaultLanguage.setValue(
      settings.defaultLanguage == frontend::DefaultLanguage::English
          ? wetype_config::DefaultLanguage::English
          : wetype_config::DefaultLanguage::Chinese);
  input->passwordProtection.setValue(settings.passwordProtection);

  auto *appearance = config.appearance.mutableValue();
  appearance->pageSize.setValue(settings.pageSize);
  appearance->vertical.setValue(settings.vertical);
  appearance->preeditPosition.setValue(
      settings.fcitx5PreeditPosition == frontend::PreeditPosition::Candidate
          ? wetype_config::PreeditPosition::Candidate
          : wetype_config::PreeditPosition::Client);

  auto *shortcuts = config.shortcuts.mutableValue();
  shortcuts->halfFull.setValue(settings.halfFullSwitch);
  shortcuts->traditionalSwitch.setValue(settings.traditionalSwitch);
  applyKeyList(settings.languageSwitchKeys, shortcuts->languageSwitchKeys);
  applyKeyList(settings.halfFullKeys, shortcuts->halfFullKeys);
  applyKeyList(settings.traditionalSwitchKeys,
               shortcuts->traditionalSwitchKeys);
}

frontend::Settings
readSettingsFromFcitxConfig(const wetype_config::WeTypeConfig &config,
                            const frontend::Settings &base) {
  frontend::Settings settings = base;
  const auto &input = *config.input;
  for (const auto &bridge : kEngineBoolBridge)
    settings.engine.*bridge.settingsMember =
        bool(*(input.*bridge.configMember));
  settings.chinesePunctuation = bool(*input.chinesePunctuation);
  settings.defaultLanguage =
      *input.defaultLanguage == wetype_config::DefaultLanguage::English
          ? frontend::DefaultLanguage::English
          : frontend::DefaultLanguage::Chinese;
  settings.passwordProtection = bool(*input.passwordProtection);

  const auto &appearance = *config.appearance;
  settings.pageSize = int(*appearance.pageSize);
  settings.vertical = bool(*appearance.vertical);
  settings.fcitx5PreeditPosition =
      *appearance.preeditPosition == wetype_config::PreeditPosition::Candidate
          ? frontend::PreeditPosition::Candidate
          : frontend::PreeditPosition::Client;

  const auto &shortcuts = *config.shortcuts;
  settings.languageSwitchKeys =
      fcitx::Key::keyListToString(*shortcuts.languageSwitchKeys);
  settings.halfFullSwitch = bool(*shortcuts.halfFull);
  settings.halfFullKeys = fcitx::Key::keyListToString(*shortcuts.halfFullKeys);
  settings.traditionalSwitch = bool(*shortcuts.traditionalSwitch);
  settings.traditionalSwitchKeys =
      fcitx::Key::keyListToString(*shortcuts.traditionalSwitchKeys);
  return settings;
}

} // namespace wetypex
