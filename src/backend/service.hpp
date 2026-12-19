#pragma once
#include <cstdint>

void configure_group_sync(uint64_t groupId, uint64_t functions,
                          uint64_t phraseVersion, uint64_t dictionaryVersion);
void service_loop();
