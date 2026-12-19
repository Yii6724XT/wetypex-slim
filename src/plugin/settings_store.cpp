#include "settings_store.hpp"
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <fcitx-utils/key.h>
#include <fcntl.h>
#include <fstream>
#include <iterator>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace wetypex {

namespace {

template <typename OptionType>
void loadKeyOption(json_object *json, OptionType &option, const char *name) {
  auto *value = wire::get(json, name);
  if (value && json_object_is_type(value, json_type_string))
    option.setValue(fcitx::Key::keyListFromString(wire::str(json, name)));
  else
    option.reset();
  auto keys = *option;
  for (auto &key : keys)
    key = key.normalize();
  option.setValue(std::move(keys));
}

void writeEngineOptionFields(json_object *json,
                             const wetype_config::InputConfig &input) {
  wire::put(json, "cloud_candidates", bool(*input.cloudCandidates));
  wire::put(json, "smart_input", bool(*input.smartInput));
  wire::put(json, "emoji_recommend", bool(*input.emojiRecommend));
  wire::put(json, "normal_emoji", bool(*input.normalEmoji));
  wire::put(json, "kaomoji", bool(*input.kaomoji));
  wire::put(json, "symbol_emoji", bool(*input.symbolEmoji));
  wire::put(json, "fuzzy_nl", bool(*input.fuzzyNl));
  wire::put(json, "fuzzy_rl", bool(*input.fuzzyRl));
  wire::put(json, "fuzzy_hf", bool(*input.fuzzyHf));
  wire::put(json, "fuzzy_gk", bool(*input.fuzzyGk));
  wire::put(json, "fuzzy_an_ang", bool(*input.fuzzyAnAng));
  wire::put(json, "fuzzy_ian_iang", bool(*input.fuzzyIanIang));
  wire::put(json, "fuzzy_uan_uang", bool(*input.fuzzyUanUang));
  wire::put(json, "fuzzy_c_ch", bool(*input.fuzzyCCh));
  wire::put(json, "fuzzy_s_sh", bool(*input.fuzzySSh));
  wire::put(json, "fuzzy_z_zh", bool(*input.fuzzyZZh));
  wire::put(json, "fuzzy_hui_fei", bool(*input.fuzzyHuiFei));
  wire::put(json, "fuzzy_en_eng", bool(*input.fuzzyEnEng));
  wire::put(json, "fuzzy_in_ing", bool(*input.fuzzyInIng));
  wire::put(json, "fuzzy_on_ong", bool(*input.fuzzyOnOng));
  wire::put(json, "fuzzy_huang_wang", bool(*input.fuzzyHuangWang));
  wire::put(json, "fuzzy_un_ong", bool(*input.fuzzyUnOng));
  wire::put(json, "fuzzy_un_iong", bool(*input.fuzzyUnIong));
  wire::put(json, "fuzzy_an_ai", bool(*input.fuzzyAnAi));
  wire::put(json, "fuzzy_eng_ong", bool(*input.fuzzyEngOng));
}

} // namespace

std::filesystem::path configPath() {
  const char *configHome = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
  return (configHome ? std::filesystem::path(configHome)
                     : std::filesystem::path(home ? home : "") / ".config") /
         "wetypex-slim/config.json";
}

std::filesystem::path runtimeRoot() {
  const char *data = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
  return (data ? std::filesystem::path(data)
               : std::filesystem::path(home ? home : "") / ".local/share") /
         "wetypex-slim";
}

std::filesystem::path stateDirectory() {
  const char *override = getenv("WETYPE_STATE_DIR");
  return override && *override ? std::filesystem::path(override)
                               : runtimeRoot() / "state";
}

std::optional<IdentityStamp> identityStamp() {
  const char *directory = getenv("WETYPE_ACCOUNT_STATE_DIR");
  const auto path = (directory ? std::filesystem::path(directory)
                               : runtimeRoot() / "account") /
                    "identity.json";
  struct stat info{};
  if (stat(path.c_str(), &info) == 0)
    return IdentityStamp{info.st_dev, info.st_ino, info.st_size,
                         info.st_mtim.tv_sec, info.st_mtim.tv_nsec,
                         info.st_ctim.tv_sec, info.st_ctim.tv_nsec};
  if (errno == ENOENT)
    return IdentityStamp{};
  return std::nullopt;
}

void storeSettings(json_object *json) {
  const auto path = configPath();
  std::error_code error;
  std::filesystem::create_directories(path.parent_path(), error);
  if (error)
    return;
  auto temporary = path;
  temporary += ".tmp";
  const auto payload = wire::dump(json) + "\n";
  int fd = open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (fd < 0)
    return;
  size_t offset = 0;
  while (offset < payload.size()) {
    ssize_t written = write(fd, payload.data() + offset, payload.size() - offset);
    if (written < 0 && errno == EINTR)
      continue;
    if (written <= 0) {
      close(fd);
      unlink(temporary.c_str());
      return;
    }
    offset += size_t(written);
  }
  bool ok = fsync(fd) == 0 && close(fd) == 0 &&
            rename(temporary.c_str(), path.c_str()) == 0;
  if (!ok)
    unlink(temporary.c_str());
  else
    chmod(path.c_str(), 0600);
}

LoadedSettings loadSettingsIntoConfig(wetype_config::WeTypeConfig &config) {
  std::ifstream f(configPath());
  std::string bytes(16385, '\0');
  f.read(bytes.data(), bytes.size());
  bytes.resize(f.gcount());
  auto j = bytes.size() > 16384 ? wire::Json{} : wire::parse(bytes);
  auto boolSetting = [&](const char *name, bool fallback) {
    auto *value = wire::get(j.get(), name);
    return value ? bool(json_object_get_boolean(value)) : fallback;
  };

  LoadedSettings result;
  result.pageSize = std::clamp(int(wire::number(j.get(), "page_size", 5)), 3, 9);
  result.vertical = json_object_get_boolean(wire::get(j.get(), "vertical"));
  result.chinesePunctuation = boolSetting("chinese_punctuation", true);
  result.networkEnabled =
      !json_object_get_boolean(wire::get(j.get(), "standalone"));

  auto *input = config.input.mutableValue();
  input->smartInput.setValue(boolSetting("smart_input", true));
  input->emojiRecommend.setValue(boolSetting("emoji_recommend", true));
  input->normalEmoji.setValue(boolSetting("normal_emoji", true));
  input->kaomoji.setValue(boolSetting("kaomoji", true));
  input->symbolEmoji.setValue(boolSetting("symbol_emoji", true));
  input->chinesePunctuation.setValue(result.chinesePunctuation);
  input->defaultLanguage.setValue(
      wire::str(j.get(), "default_language") == "english"
          ? wetype_config::DefaultLanguage::English
          : wetype_config::DefaultLanguage::Chinese);
  input->fuzzyNl.setValue(boolSetting("fuzzy_nl", false));
  input->fuzzyRl.setValue(boolSetting("fuzzy_rl", false));
  input->fuzzyHf.setValue(boolSetting("fuzzy_hf", false));
  input->fuzzyGk.setValue(boolSetting("fuzzy_gk", false));
  input->fuzzyAnAng.setValue(boolSetting("fuzzy_an_ang", false));
  input->fuzzyIanIang.setValue(boolSetting("fuzzy_ian_iang", false));
  input->fuzzyUanUang.setValue(boolSetting("fuzzy_uan_uang", false));
  input->fuzzyCCh.setValue(boolSetting("fuzzy_c_ch", false));
  input->fuzzySSh.setValue(boolSetting("fuzzy_s_sh", false));
  input->fuzzyZZh.setValue(boolSetting("fuzzy_z_zh", false));
  input->fuzzyHuiFei.setValue(boolSetting("fuzzy_hui_fei", false));
  input->fuzzyEnEng.setValue(boolSetting("fuzzy_en_eng", false));
  input->fuzzyInIng.setValue(boolSetting("fuzzy_in_ing", false));
  input->fuzzyOnOng.setValue(boolSetting("fuzzy_on_ong", false));
  input->fuzzyHuangWang.setValue(boolSetting("fuzzy_huang_wang", false));
  input->fuzzyUnOng.setValue(boolSetting("fuzzy_un_ong", false));
  input->fuzzyUnIong.setValue(boolSetting("fuzzy_un_iong", false));
  input->fuzzyAnAi.setValue(boolSetting("fuzzy_an_ai", false));
  input->fuzzyEngOng.setValue(boolSetting("fuzzy_eng_ong", false));
  input->cloudCandidates.setValue(boolSetting("cloud_candidates", true));
  input->standalone.setValue(!result.networkEnabled);

  auto *appearance = config.appearance.mutableValue();
  appearance->pageSize.setValue(result.pageSize);
  appearance->vertical.setValue(result.vertical);
  appearance->preeditPosition.setValue(
      wire::str(j.get(), "preedit_position") == "candidate"
          ? wetype_config::PreeditPosition::Candidate
          : wetype_config::PreeditPosition::Client);

  auto *shortcuts = config.shortcuts.mutableValue();
  shortcuts->shiftSwitch.setValue(boolSetting("shift_switch", true));
  shortcuts->ctrlSwitch.setValue(boolSetting("ctrl_switch", false));
  shortcuts->halfFull.setValue(boolSetting("half_full_switch", false));
  shortcuts->traditionalSwitch.setValue(
      boolSetting("traditional_switch", false));
  loadKeyOption(j.get(), shortcuts->languageSwitchKeys, "language_switch_keys");
  loadKeyOption(j.get(), shortcuts->halfFullKeys, "half_full_keys");
  loadKeyOption(j.get(), shortcuts->traditionalSwitchKeys,
                "traditional_switch_keys");

  auto *devices = config.devices.mutableValue();
  devices->clipboardSync.setValue(boolSetting("device_clipboard_sync", false));
  devices->dictionarySync.setValue(
      boolSetting("device_dictionary_sync", false));
  devices->phraseSync.setValue(boolSetting("device_phrase_sync", false));

  for (const char *key :
       {"page_size", "vertical", "preedit_position", "chinese_punctuation"})
    if (j && json_object_is_type(j.get(), json_type_object))
      json_object_object_del(j.get(), key);
  result.engineSettings = std::move(j);
  return result;
}

void saveConfigToFile(const wetype_config::WeTypeConfig &config) {
  const auto path = configPath();
  std::ifstream oldFile(path);
  std::string oldBytes((std::istreambuf_iterator<char>(oldFile)), {});
  auto json = wire::parse(oldBytes);
  if (!json || !json_object_is_type(json.get(), json_type_object))
    json = wire::object();

  const auto &input = *config.input;
  writeEngineOptionFields(json.get(), input);
  wire::put(json.get(), "chinese_punctuation", bool(*input.chinesePunctuation));
  wire::put(json.get(), "standalone", bool(*input.standalone));
  wire::put(json.get(), "default_language",
            std::string(*input.defaultLanguage ==
                                wetype_config::DefaultLanguage::English
                            ? "english"
                            : "chinese"));

  const auto &appearance = *config.appearance;
  wire::put(json.get(), "page_size", int64_t(*appearance.pageSize));
  wire::put(json.get(), "vertical", bool(*appearance.vertical));
  wire::put(json.get(), "preedit_position",
            std::string(*appearance.preeditPosition ==
                                wetype_config::PreeditPosition::Candidate
                            ? "candidate"
                            : "client"));

  const auto &shortcuts = *config.shortcuts;
  wire::put(json.get(), "shift_switch", bool(*shortcuts.shiftSwitch));
  wire::put(json.get(), "ctrl_switch", bool(*shortcuts.ctrlSwitch));
  wire::put(json.get(), "half_full_switch", bool(*shortcuts.halfFull));
  wire::put(json.get(), "traditional_switch",
            bool(*shortcuts.traditionalSwitch));
  wire::put(json.get(), "language_switch_keys",
            fcitx::Key::keyListToString(*shortcuts.languageSwitchKeys));
  wire::put(json.get(), "half_full_keys",
            fcitx::Key::keyListToString(*shortcuts.halfFullKeys));
  wire::put(json.get(), "traditional_switch_keys",
            fcitx::Key::keyListToString(*shortcuts.traditionalSwitchKeys));

  const auto &devices = *config.devices;
  wire::put(json.get(), "device_clipboard_sync", bool(*devices.clipboardSync));
  wire::put(json.get(), "device_dictionary_sync",
            bool(*devices.dictionarySync));
  wire::put(json.get(), "device_phrase_sync", bool(*devices.phraseSync));

  storeSettings(json.get());
}

bool isFrontendOnlyConfigChange(const wetype_config::WeTypeConfig &before,
                                const wetype_config::WeTypeConfig &after) {
  auto copy = after;
  copy.appearance.mutableValue()->pageSize.setValue(
      *before.appearance->pageSize);
  copy.appearance.mutableValue()->vertical.setValue(
      *before.appearance->vertical);
  copy.appearance.mutableValue()->preeditPosition.setValue(
      *before.appearance->preeditPosition);
  copy.input.mutableValue()->chinesePunctuation.setValue(
      *before.input->chinesePunctuation);
  copy.input.mutableValue()->defaultLanguage.setValue(
      *before.input->defaultLanguage);
  copy.shortcuts.mutableValue()->shiftSwitch.setValue(
      *before.shortcuts->shiftSwitch);
  copy.shortcuts.mutableValue()->ctrlSwitch.setValue(
      *before.shortcuts->ctrlSwitch);
  copy.shortcuts.mutableValue()->languageSwitchKeys.setValue(
      *before.shortcuts->languageSwitchKeys);
  copy.shortcuts.mutableValue()->halfFull.setValue(*before.shortcuts->halfFull);
  copy.shortcuts.mutableValue()->halfFullKeys.setValue(
      *before.shortcuts->halfFullKeys);
  copy.shortcuts.mutableValue()->traditionalSwitch.setValue(
      *before.shortcuts->traditionalSwitch);
  copy.shortcuts.mutableValue()->traditionalSwitchKeys.setValue(
      *before.shortcuts->traditionalSwitchKeys);
  return copy == before;
}

void appendEngineConfigFields(json_object *json,
                              const wetype_config::WeTypeConfig &config,
                              bool chinesePunctuation, bool traditional) {
  wire::put(json, "chinese_punctuation", int64_t(chinesePunctuation));
  writeEngineOptionFields(json, *config.input);
  wire::put(json, "traditional", int64_t(traditional));
}

} // namespace wetypex
