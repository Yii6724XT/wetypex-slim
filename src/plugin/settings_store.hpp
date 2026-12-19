#pragma once
#include "../common/json.hpp"
#include "config.hpp"
#include <ctime>
#include <filesystem>
#include <optional>
#include <sys/types.h>
#include <tuple>

namespace wetypex {

using IdentityStamp =
    std::tuple<dev_t, ino_t, off_t, time_t, long, time_t, long>;

struct LoadedSettings {
  int pageSize = 5;
  bool vertical = false;
  bool chinesePunctuation = true;
  bool networkEnabled = true;
  wire::Json engineSettings;
};

std::filesystem::path configPath();
std::filesystem::path runtimeRoot();
std::filesystem::path stateDirectory();
std::optional<IdentityStamp> identityStamp();
void storeSettings(json_object *json);
LoadedSettings loadSettingsIntoConfig(wetype_config::WeTypeConfig &config);
void saveConfigToFile(const wetype_config::WeTypeConfig &config);
bool isFrontendOnlyConfigChange(const wetype_config::WeTypeConfig &before,
                                const wetype_config::WeTypeConfig &after);
void appendEngineConfigFields(json_object *json,
                              const wetype_config::WeTypeConfig &config,
                              bool chinesePunctuation, bool traditional);

} // namespace wetypex
