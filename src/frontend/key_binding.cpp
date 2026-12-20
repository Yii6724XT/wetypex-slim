#include "key_binding.hpp"
#include <algorithm>
#include <cctype>

namespace wetypex::frontend {

namespace {

bool equalsIgnoreCase(std::string_view a, std::string_view b) {
  if (a.size() != b.size())
    return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(a[i])) !=
        std::tolower(static_cast<unsigned char>(b[i])))
      return false;
  }
  return true;
}

uint32_t parseModifierName(std::string_view token) {
  if (equalsIgnoreCase(token, "shift"))
    return ModShift;
  if (equalsIgnoreCase(token, "control") || equalsIgnoreCase(token, "ctrl"))
    return ModControl;
  if (equalsIgnoreCase(token, "alt") || equalsIgnoreCase(token, "mod1"))
    return ModAlt;
  if (equalsIgnoreCase(token, "super") || equalsIgnoreCase(token, "meta") ||
      equalsIgnoreCase(token, "mod4"))
    return ModSuper;
  return ModNone;
}

uint32_t parseKeysymName(std::string_view name) {
  if (name.size() == 1) {
    const auto ch = static_cast<unsigned char>(name[0]);
    return (ch >= 0x21 && ch <= 0x7e) ? uint32_t(ch) : 0;
  }
  struct NamedKey {
    std::string_view name;
    uint32_t sym;
  };
  constexpr NamedKey kNamedKeys[] = {
      {"Shift_L", 0xffe1},      {"Shift_R", 0xffe2},
      {"Control_L", 0xffe3},    {"Control_R", 0xffe4},
      {"Caps_Lock", 0xffe5},    {"Meta_L", 0xffe7},
      {"Meta_R", 0xffe8},       {"Alt_L", 0xffe9},
      {"Alt_R", 0xffea},        {"Super_L", 0xffeb},
      {"Super_R", 0xffec},      {"space", 0x0020},
      {"Tab", 0xff09},          {"ISO_Left_Tab", 0xfe20},
      {"Return", 0xff0d},       {"Enter", 0xff0d},
      {"KP_Enter", 0xff8d},     {"Escape", 0xff1b},
      {"Esc", 0xff1b},          {"BackSpace", 0xff08},
      {"Delete", 0xffff},       {"Insert", 0xff63},
      {"Home", 0xff50},         {"Left", 0xff51},
      {"Up", 0xff52},           {"Right", 0xff53},
      {"Down", 0xff54},         {"Page_Up", 0xff55},
      {"Prior", 0xff55},        {"Page_Down", 0xff56},
      {"Next", 0xff56},         {"End", 0xff57},
      {"comma", 0x002c},        {"minus", 0x002d},
      {"period", 0x002e},       {"slash", 0x002f},
      {"semicolon", 0x003b},    {"equal", 0x003d},
      {"plus", 0x002b},         {"bracketleft", 0x005b},
      {"backslash", 0x005c},    {"bracketright", 0x005d},
      {"apostrophe", 0x0027},   {"grave", 0x0060},
  };
  for (const auto &entry : kNamedKeys) {
    if (equalsIgnoreCase(name, entry.name))
      return entry.sym;
  }
  if ((name.size() == 2 || name.size() == 3) &&
      (name[0] == 'F' || name[0] == 'f')) {
    int num = 0;
    bool ok = true;
    for (size_t i = 1; i < name.size(); ++i) {
      if (name[i] < '0' || name[i] > '9') {
        ok = false;
        break;
      }
      num = num * 10 + (name[i] - '0');
    }
    if (ok && num >= 1 && num <= 12)
      return 0xffbe + uint32_t(num - 1);
  }
  return 0;
}

KeySpec normalizeKey(uint32_t sym, uint32_t mods) {
  mods &= (ModShift | ModControl | ModAlt | ModSuper);
  if (sym >= 'a' && sym <= 'z' && (mods & ModShift))
    sym = uint32_t(sym - 'a' + 'A');
  return KeySpec{sym, mods};
}

} // namespace

uint32_t modifierBitForKeysym(uint32_t sym) {
  switch (sym) {
  case 0xffe1: // Shift_L
  case 0xffe2: // Shift_R
    return ModShift;
  case 0xffe3: // Control_L
  case 0xffe4: // Control_R
    return ModControl;
  case 0xffe7: // Meta_L
  case 0xffe8: // Meta_R
  case 0xffe9: // Alt_L
  case 0xffea: // Alt_R
    return ModAlt;
  case 0xffeb: // Super_L
  case 0xffec: // Super_R
    return ModSuper;
  default:
    return ModNone;
  }
}

bool KeySpec::isModifier() const { return modifierBitForKeysym(sym) != ModNone; }

std::vector<KeySpec> parseKeyList(std::string_view text) {
  std::vector<KeySpec> result;
  size_t pos = 0;
  while (pos < text.size()) {
    while (pos < text.size() &&
           std::isspace(static_cast<unsigned char>(text[pos])))
      ++pos;
    if (pos >= text.size())
      break;
    size_t end = pos;
    while (end < text.size() &&
           !std::isspace(static_cast<unsigned char>(text[end])))
      ++end;
    std::string_view token = text.substr(pos, end - pos);
    pos = end;

    uint32_t mods = ModNone;
    uint32_t sym = 0;
    size_t partStart = 0;
    for (;;) {
      const size_t plus = token.find('+', partStart);
      if (plus == std::string_view::npos) {
        sym = parseKeysymName(token.substr(partStart));
        break;
      }
      const std::string_view part = token.substr(partStart, plus - partStart);
      const uint32_t bit = parseModifierName(part);
      if (bit != ModNone) {
        mods |= bit;
        partStart = plus + 1;
      } else if (plus + 1 == token.size() && part.empty()) {
        // Handle bare "+" or "Control++"
        sym = '+';
        break;
      } else {
        sym = 0;
        break;
      }
    }
    if (sym) {
      KeySpec spec = normalizeKey(sym, mods);
      // Avoid duplicate entries.
      if (std::none_of(result.begin(), result.end(), [&](const KeySpec &existing) {
            return existing.sym == spec.sym && existing.mods == spec.mods;
          }))
        result.push_back(spec);
    }
  }
  return result;
}

bool matchesKey(const std::vector<KeySpec> &list, uint32_t sym, uint32_t mods) {
  const KeySpec normalized = normalizeKey(sym, mods);
  return std::any_of(list.begin(), list.end(), [&](const KeySpec &spec) {
    return spec.sym == normalized.sym && spec.mods == normalized.mods;
  });
}

bool isReleaseOfModifier(const KeySpec &candidate, uint32_t sym,
                         uint32_t mods) {
  if (!candidate.isModifier())
    return false;
  const uint32_t releasedBit = modifierBitForKeysym(sym);
  if (releasedBit == ModNone)
    return false;
  const uint32_t cleanMods = mods & (ModShift | ModControl | ModAlt | ModSuper);
  const uint32_t candBit = modifierBitForKeysym(candidate.sym);
  const uint32_t expectedMods = candidate.mods | candBit;
  if (sym == candidate.sym &&
      (cleanMods == candidate.mods || cleanMods == expectedMods))
    return true;
  // For multi-modifier bindings (e.g. Alt+Shift_L), releasing the other
  // modifier first also counts as releasing the candidate.
  if (candidate.mods != ModNone && (expectedMods & releasedBit) &&
      cleanMods == expectedMods)
    return true;
  return false;
}

} // namespace wetypex::frontend
