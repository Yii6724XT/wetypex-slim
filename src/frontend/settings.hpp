#pragma once
#include "../common/json.hpp"
#include <ctime>
#include <filesystem>
#include <optional>
#include <string>
#include <sys/types.h>
#include <tuple>

namespace wetypex::frontend {

using IdentityStamp =
    std::tuple<dev_t, ino_t, off_t, time_t, long, time_t, long>;

enum class DefaultLanguage { Chinese, English };
enum class PreeditPosition { Client, Candidate };
enum class FrontendTarget { All, Fcitx5, IBus };

struct EngineSettings {
  bool cloudCandidates = true;
  bool smartInput = true;
  bool emojiRecommend = true;
  bool normalEmoji = true;
  bool kaomoji = true;
  bool symbolEmoji = true;
  bool fuzzyNl = false;
  bool fuzzyRl = false;
  bool fuzzyHf = false;
  bool fuzzyGk = false;
  bool fuzzyAnAng = false;
  bool fuzzyIanIang = false;
  bool fuzzyUanUang = false;
  bool fuzzyCCh = false;
  bool fuzzySSh = false;
  bool fuzzyZZh = false;
  bool fuzzyHuiFei = false;
  bool fuzzyEnEng = false;
  bool fuzzyInIng = false;
  bool fuzzyOnOng = false;
  bool fuzzyHuangWang = false;
  bool fuzzyUnOng = false;
  bool fuzzyUnIong = false;
  bool fuzzyAnAi = false;
  bool fuzzyEngOng = false;
  bool standalone = false;

  bool operator==(const EngineSettings &other) const;
  bool operator!=(const EngineSettings &other) const {
    return !(*this == other);
  }
};

struct Settings {
  EngineSettings engine;
  bool chinesePunctuation = true;
  DefaultLanguage defaultLanguage = DefaultLanguage::Chinese;
  bool passwordProtection = true;
  int pageSize = 5;
  bool vertical = false;
  PreeditPosition fcitx5PreeditPosition = PreeditPosition::Client;
  PreeditPosition ibusPreeditPosition = PreeditPosition::Candidate;
  std::string languageSwitchKeys = "Shift_L Shift_R";
  bool halfFullSwitch = false;
  std::string halfFullKeys = "Shift+space";
  bool traditionalSwitch = false;
  std::string traditionalSwitchKeys = "Control+Shift+F";

  bool networkEnabled() const { return !engine.standalone; }
};

struct LoadedSettings {
  Settings settings;
  wire::Json rawEngineSettings;
};

std::filesystem::path configPath();
std::filesystem::path runtimeRoot();
std::optional<IdentityStamp> identityStamp();
void storeSettingsJson(json_object *json);
LoadedSettings loadSettings();
void saveSettings(const Settings &settings,
                  FrontendTarget target = FrontendTarget::All);
void appendEngineConfigFields(json_object *json, const EngineSettings &engine,
                              bool chinesePunctuation, bool traditional);

} // namespace wetypex::frontend
