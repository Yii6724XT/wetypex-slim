#pragma once
#include "../frontend/settings.hpp"
#include "config.hpp"

namespace wetypex {

void applySettingsToFcitxConfig(const frontend::Settings &settings,
                                wetype_config::WeTypeConfig &config);
frontend::Settings
readSettingsFromFcitxConfig(const wetype_config::WeTypeConfig &config,
                            const frontend::Settings &base = {});

} // namespace wetypex
