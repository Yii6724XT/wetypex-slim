#include "settings.hpp"
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <fstream>
#include <iterator>
#include <sys/stat.h>
#include <unistd.h>

namespace wetypex::frontend {

namespace {

struct EngineBoolSpec {
  const char *key;
  bool EngineSettings::*member;
  bool fallback;
};

constexpr EngineBoolSpec kEngineBoolSpecs[] = {
    {"cloud_candidates", &EngineSettings::cloudCandidates, true},
    {"smart_input", &EngineSettings::smartInput, true},
    {"emoji_recommend", &EngineSettings::emojiRecommend, true},
    {"normal_emoji", &EngineSettings::normalEmoji, true},
    {"kaomoji", &EngineSettings::kaomoji, true},
    {"symbol_emoji", &EngineSettings::symbolEmoji, true},
    {"fuzzy_nl", &EngineSettings::fuzzyNl, false},
    {"fuzzy_rl", &EngineSettings::fuzzyRl, false},
    {"fuzzy_hf", &EngineSettings::fuzzyHf, false},
    {"fuzzy_gk", &EngineSettings::fuzzyGk, false},
    {"fuzzy_an_ang", &EngineSettings::fuzzyAnAng, false},
    {"fuzzy_ian_iang", &EngineSettings::fuzzyIanIang, false},
    {"fuzzy_uan_uang", &EngineSettings::fuzzyUanUang, false},
    {"fuzzy_c_ch", &EngineSettings::fuzzyCCh, false},
    {"fuzzy_s_sh", &EngineSettings::fuzzySSh, false},
    {"fuzzy_z_zh", &EngineSettings::fuzzyZZh, false},
    {"fuzzy_hui_fei", &EngineSettings::fuzzyHuiFei, false},
    {"fuzzy_en_eng", &EngineSettings::fuzzyEnEng, false},
    {"fuzzy_in_ing", &EngineSettings::fuzzyInIng, false},
    {"fuzzy_on_ong", &EngineSettings::fuzzyOnOng, false},
    {"fuzzy_huang_wang", &EngineSettings::fuzzyHuangWang, false},
    {"fuzzy_un_ong", &EngineSettings::fuzzyUnOng, false},
    {"fuzzy_un_iong", &EngineSettings::fuzzyUnIong, false},
    {"fuzzy_an_ai", &EngineSettings::fuzzyAnAi, false},
    {"fuzzy_eng_ong", &EngineSettings::fuzzyEngOng, false},
};

void writeEngineBoolFields(json_object *json, const EngineSettings &engine) {
  for (const auto &spec : kEngineBoolSpecs)
    wire::put(json, spec.key, engine.*spec.member);
}

void readStringSetting(json_object *json, const char *name,
                       std::string &target) {
  auto *value = wire::get(json, name);
  if (value && json_object_is_type(value, json_type_string))
    target = wire::str(json, name);
}

std::optional<PreeditPosition> readPreeditPosition(json_object *json,
                                                   const char *key) {
  auto *value = wire::get(json, key);
  if (!value || !json_object_is_type(value, json_type_string))
    return std::nullopt;
  const std::string raw = wire::str(json, key);
  if (raw == "candidate")
    return PreeditPosition::Candidate;
  if (raw == "client")
    return PreeditPosition::Client;
  return std::nullopt;
}

std::string preeditPositionToString(PreeditPosition pos) {
  return pos == PreeditPosition::Candidate ? "candidate" : "client";
}

} // namespace

bool EngineSettings::operator==(const EngineSettings &other) const {
  if (standalone != other.standalone)
    return false;
  return std::all_of(
      std::begin(kEngineBoolSpecs), std::end(kEngineBoolSpecs),
      [&](const auto &spec) { return this->*spec.member == other.*spec.member; });
}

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

void storeSettingsJson(json_object *json) {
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

LoadedSettings loadSettings() {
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
  auto &s = result.settings;
  for (const auto &spec : kEngineBoolSpecs)
    s.engine.*spec.member = boolSetting(spec.key, spec.fallback);
  s.engine.standalone = bool(json_object_get_boolean(wire::get(j.get(), "standalone")));

  s.pageSize = std::clamp(int(wire::number(j.get(), "page_size", 5)), 3, 9);
  s.vertical = json_object_get_boolean(wire::get(j.get(), "vertical"));
  s.chinesePunctuation = boolSetting("chinese_punctuation", true);
  s.defaultLanguage = wire::str(j.get(), "default_language") == "english"
                          ? DefaultLanguage::English
                          : DefaultLanguage::Chinese;
  s.passwordProtection = boolSetting("password_protection", true);
  const auto legacyPreedit = readPreeditPosition(j.get(), "preedit_position");
  s.fcitx5PreeditPosition =
      readPreeditPosition(j.get(), "fcitx5_preedit_position")
          .value_or(legacyPreedit.value_or(PreeditPosition::Client));
  s.ibusPreeditPosition = readPreeditPosition(j.get(), "ibus_preedit_position")
                              .value_or(PreeditPosition::Candidate);
  s.halfFullSwitch = boolSetting("half_full_switch", false);
  s.traditionalSwitch = boolSetting("traditional_switch", false);
  readStringSetting(j.get(), "language_switch_keys", s.languageSwitchKeys);
  readStringSetting(j.get(), "half_full_keys", s.halfFullKeys);
  readStringSetting(j.get(), "traditional_switch_keys", s.traditionalSwitchKeys);

  for (const char *key :
       {"page_size", "vertical", "preedit_position", "fcitx5_preedit_position",
        "ibus_preedit_position", "chinese_punctuation", "default_language",
        "password_protection", "language_switch_keys", "half_full_switch",
        "half_full_keys", "traditional_switch", "traditional_switch_keys"})
    if (j && json_object_is_type(j.get(), json_type_object))
      json_object_object_del(j.get(), key);
  result.rawEngineSettings = std::move(j);
  return result;
}

void saveSettings(const Settings &settings, FrontendTarget target) {
  const auto path = configPath();
  std::ifstream oldFile(path);
  std::string oldBytes((std::istreambuf_iterator<char>(oldFile)), {});
  auto json = wire::parse(oldBytes);
  if (!json || !json_object_is_type(json.get(), json_type_object))
    json = wire::object();

  writeEngineBoolFields(json.get(), settings.engine);
  wire::put(json.get(), "standalone", settings.engine.standalone);
  wire::put(json.get(), "chinese_punctuation", settings.chinesePunctuation);
  wire::put(json.get(), "password_protection", settings.passwordProtection);
  wire::put(json.get(), "default_language",
            std::string(settings.defaultLanguage == DefaultLanguage::English
                            ? "english"
                            : "chinese"));
  wire::put(json.get(), "page_size", int64_t(settings.pageSize));
  wire::put(json.get(), "vertical", settings.vertical);
  if (target == FrontendTarget::All || target == FrontendTarget::Fcitx5) {
    wire::put(json.get(), "fcitx5_preedit_position",
              preeditPositionToString(settings.fcitx5PreeditPosition));
    json_object_object_del(json.get(), "preedit_position");
  }
  if (target == FrontendTarget::All || target == FrontendTarget::IBus) {
    wire::put(json.get(), "ibus_preedit_position",
              preeditPositionToString(settings.ibusPreeditPosition));
  }
  wire::put(json.get(), "half_full_switch", settings.halfFullSwitch);
  wire::put(json.get(), "traditional_switch", settings.traditionalSwitch);
  wire::put(json.get(), "language_switch_keys", settings.languageSwitchKeys);
  wire::put(json.get(), "half_full_keys", settings.halfFullKeys);
  wire::put(json.get(), "traditional_switch_keys",
            settings.traditionalSwitchKeys);

  storeSettingsJson(json.get());
}

void appendEngineConfigFields(json_object *json, const EngineSettings &engine,
                              bool chinesePunctuation, bool traditional) {
  wire::put(json, "chinese_punctuation", int64_t(chinesePunctuation));
  writeEngineBoolFields(json, engine);
  wire::put(json, "traditional", int64_t(traditional));
}

} // namespace wetypex::frontend
