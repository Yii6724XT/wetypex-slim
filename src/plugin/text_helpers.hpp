#pragma once
#include "../common/json.hpp"
#include <cstddef>
#include <fcitx-utils/key.h>
#include <fcitx-utils/keysym.h>
#include <string_view>

namespace wetypex {

struct PunctuationEntry {
  char ascii;
  const char *full;
  const char *englishFull;
  const char *normal;
  const char *englishHalf;
  bool alternatingQuote;
};

const PunctuationEntry *punctuationEntry(char ascii);
size_t firstUtf8Size(std::string_view text);
size_t candidateArraySize(json_object *array);
bool bareModifier(const fcitx::Key &key);
bool normalizeKeypadSym(fcitx::KeySym &sym);

} // namespace wetypex
