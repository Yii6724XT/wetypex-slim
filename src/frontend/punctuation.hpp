#pragma once
#include "../common/json.hpp"
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace wetypex::frontend {

struct PunctuationEntry {
  char ascii;
  const char *full;
  const char *englishFull;
  const char *normal;
  const char *englishHalf;
  bool alternatingQuote;
};

const PunctuationEntry *punctuationEntry(char ascii);
std::string resolvePunctuation(char ascii, bool fullWidth,
                               bool chinesePunctuation, bool asciiMode,
                               bool &doubleQuoteLeft, bool &singleQuoteLeft);
std::string toFullWidthAscii(char ascii);
size_t firstUtf8Size(std::string_view text);
size_t previousUtf8Offset(std::string_view text, size_t offset,
                          size_t minOffset = 0);
size_t candidateArraySize(json_object *array);
bool normalizeKeypadKeysym(uint32_t &keysym);
std::string formatModeDescription(bool english, bool traditional,
                                  bool fullWidth, bool chinesePunctuation);

} // namespace wetypex::frontend
