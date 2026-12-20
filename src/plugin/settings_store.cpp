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

struct BoolOptionSpec {
  const char *key;
  fcitx::Option<bool> wetype_config::InputConfig::*member;
  bool fallback;
};

constexpr BoolOptionSpec kEngineBoolOptions[] = {
    {"cloud_candidates", &wetype_config::InputConfig::cloudCandidates, true},
    {"smart_input", &wetype_config::InputConfig::smartInput, true},
    {"emoji_recommend", &wetype_config::InputConfig::emojiRecommend, true},
    {"normal_emoji", &wetype_config::InputConfig::normalEmoji, true},
    {"kaomoji", &wetype_config::InputConfig::kaomoji, true},
    {"symbol_emoji", &wetype_config::InputConfig::symbolEmoji, true},
    {"fuzzy_nl", &wetype_config::InputConfig::fuzzyNl, false},
    {"fuzzy_rl", &wetype_config::InputConfig::fuzzyRl, false},
    {"fuzzy_hf", &wetype_config::InputConfig::fuzzyHf, false},
    {"fuzzy_gk", &wetype_config::InputConfig::fuzzyGk, false},
    {"fuzzy_an_ang", &wetype_config::InputConfig::fuzzyAnAng, false},
    {"fuzzy_ian_iang", &wetype_config::InputConfig::fuzzyIanIang, false},
    {"fuzzy_uan_uang", &wetype_config::InputConfig::fuzzyUanUang, false},
    {"fuzzy_c_ch", &wetype_config::InputConfig::fuzzyCCh, false},
    {"fuzzy_s_sh", &wetype_config::InputConfig::fuzzySSh, false},
    {"fuzzy_z_zh", &wetype_config::InputConfig::fuzzyZZh, false},
    {"fuzzy_hui_fei", &wetype_config::InputConfig::fuzzyHuiFei, false},
    {"fuzzy_en_eng", &wetype_config::InputConfig::fuzzyEnEng, false},
    {"fuzzy_in_ing", &wetype_config::InputConfig::fuzzyInIng, false},
    {"fuzzy_on_ong", &wetype_config::InputConfig::fuzzyOnOng, false},
    {"fuzzy_huang_wang", &wetype_config::InputConfig::fuzzyHuangWang, false},
    {"fuzzy_un_ong", &wetype_config::InputConfig::fuzzyUnOng, false},
    {"fuzzy_un_iong", &wetype_config::InputConfig::fuzzyUnIong, false},
    {"fuzzy_an_ai", &wetype_config::InputConfig::fuzzyAnAi, false},
    {"fuzzy_eng_ong", &wetype_config::InputConfig::fuzzyEngOng, false},
};

void writeEngineOptionFields(json_object *json,
                             const wetype_config::InputConfig &input) {
  for (const auto &spec : kEngineBoolOptions)
    wire::put(json, spec.key, bool(*(input.*spec.member)));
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
  for (const auto &spec : kEngineBoolOptions)
    (input->*spec.member).setValue(boolSetting(spec.key, spec.fallback));
  input->chinesePunctuation.setValue(result.chinesePunctuation);
  input->defaultLanguage.setValue(
      wire::str(j.get(), "default_language") == "english"
          ? wetype_config::DefaultLanguage::English
          : wetype_config::DefaultLanguage::Chinese);
  input->standalone.setValue(!result.networkEnabled);
  input->passwordProtection.setValue(boolSetting("password_protection", true));

  auto *appearance = config.appearance.mutableValue();
  appearance->pageSize.setValue(result.pageSize);
  appearance->vertical.setValue(result.vertical);
  appearance->preeditPosition.setValue(
      wire::str(j.get(), "preedit_position") == "candidate"
          ? wetype_config::PreeditPosition::Candidate
          : wetype_config::PreeditPosition::Client);

  auto *shortcuts = config.shortcuts.mutableValue();
  shortcuts->halfFull.setValue(boolSetting("half_full_switch", false));
  shortcuts->traditionalSwitch.setValue(
      boolSetting("traditional_switch", false));
  loadKeyOption(j.get(), shortcuts->languageSwitchKeys, "language_switch_keys");
  loadKeyOption(j.get(), shortcuts->halfFullKeys, "half_full_keys");
  loadKeyOption(j.get(), shortcuts->traditionalSwitchKeys,
                "traditional_switch_keys");

  for (const char *key :
       {"page_size", "vertical", "preedit_position", "chinese_punctuation",
        "default_language", "password_protection", "language_switch_keys",
        "half_full_switch", "half_full_keys", "traditional_switch",
        "traditional_switch_keys"})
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
  wire::put(json.get(), "password_protection",
            bool(*input.passwordProtection));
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
  wire::put(json.get(), "half_full_switch", bool(*shortcuts.halfFull));
  wire::put(json.get(), "traditional_switch",
            bool(*shortcuts.traditionalSwitch));
  wire::put(json.get(), "language_switch_keys",
            fcitx::Key::keyListToString(*shortcuts.languageSwitchKeys));
  wire::put(json.get(), "half_full_keys",
            fcitx::Key::keyListToString(*shortcuts.halfFullKeys));
  wire::put(json.get(), "traditional_switch_keys",
            fcitx::Key::keyListToString(*shortcuts.traditionalSwitchKeys));

  storeSettings(json.get());
}

bool isFrontendOnlyConfigChange(const wetype_config::WeTypeConfig &before,
                                const wetype_config::WeTypeConfig &after) {
  const auto &lhs = *before.input;
  const auto &rhs = *after.input;
  if (*lhs.standalone != *rhs.standalone)
    return false;
  return std::all_of(std::begin(kEngineBoolOptions),
                     std::end(kEngineBoolOptions), [&](const auto &spec) {
                       return *(lhs.*spec.member) == *(rhs.*spec.member);
                     });
}

void appendEngineConfigFields(json_object *json,
                              const wetype_config::WeTypeConfig &config,
                              bool chinesePunctuation, bool traditional) {
  wire::put(json, "chinese_punctuation", int64_t(chinesePunctuation));
  writeEngineOptionFields(json, *config.input);
  wire::put(json, "traditional", int64_t(traditional));
}

} // namespace wetypex
