#pragma once
#include <cstdint>
#include <string_view>
#include <vector>

namespace wetypex::frontend {

enum ModMask : uint32_t {
  ModNone = 0,
  ModShift = 1u << 0,
  ModControl = 1u << 1,
  ModAlt = 1u << 2,
  ModSuper = 1u << 3,
};

struct KeySpec {
  uint32_t sym = 0;
  uint32_t mods = ModNone;

  bool isModifier() const;
};

uint32_t modifierBitForKeysym(uint32_t sym);
std::vector<KeySpec> parseKeyList(std::string_view text);
bool matchesKey(const std::vector<KeySpec> &list, uint32_t sym, uint32_t mods);
bool isReleaseOfModifier(const KeySpec &candidate, uint32_t sym, uint32_t mods);

} // namespace wetypex::frontend
