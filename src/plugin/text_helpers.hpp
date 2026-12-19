#pragma once
#include "../common/json.hpp"
#include <cstddef>
#include <cstdint>
#include <fcitx-utils/key.h>
#include <fcitx-utils/keysym.h>
#include <string>
#include <string_view>
#include <utility>

namespace wetypex {

struct PunctuationEntry {
  char ascii;
  const char *full;
  const char *englishFull;
  const char *normal;
  const char *englishHalf;
  uint8_t pairType;
};

const PunctuationEntry *punctuationEntry(char ascii);
size_t firstUtf8Size(std::string_view text);
std::pair<std::string, std::string> splitPair(const std::string &text);
size_t candidateArraySize(json_object *array);
std::string formatPinyinPreedit(const std::string &raw);
size_t displayCursorForRaw(const std::string &raw,
                           const std::string &displayed, size_t rawCursor);
bool bareModifier(const fcitx::Key &key);
bool normalizeKeypadSym(fcitx::KeySym &sym);

} // namespace wetypex
