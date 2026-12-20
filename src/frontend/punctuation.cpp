#include "punctuation.hpp"
#include <algorithm>
#include <iterator>

namespace wetypex::frontend {

namespace {

constexpr PunctuationEntry kPunctuation[] = {
    {' ', "　", "　", " ", " ", false},
    {'!', "！", "！", "！", "!", false},
    {'\"', "“”", "＂", "“”", "\"", true},
    {'#', "＃", "＃", "#", "#", false},
    {'$', "＄", "＄", "¥", "$", false},
    {'%', "％", "％", "%", "%", false},
    {'&', "＆", "＆", "&", "&", false},
    {'\'', "‘’", "＇", "‘’", "'", true},
    {'(', "（", "（", "（", "(", false},
    {')', "）", "）", "）", ")", false},
    {'*', "＊", "＊", "*", "*", false},
    {'+', "＋", "＋", "+", "+", false},
    {',', "，", "，", "，", ",", false},
    {'-', "－", "－", "-", "-", false},
    {'.', "。", "．", "。", ".", false},
    {'/', "／", "／", "/", "/", false},
    {':', "：", "：", "：", ":", false},
    {';', "；", "；", "；", ";", false},
    {'<', "《", "＜", "《", "<", false},
    {'=', "＝", "＝", "=", "=", false},
    {'>', "》", "＞", "》", ">", false},
    {'?', "？", "？", "？", "?", false},
    {'@', "＠", "＠", "@", "@", false},
    {'[', "［", "［", "【", "[", false},
    {'\\', "、", "＼", "、", "\\", false},
    {']', "］", "］", "】", "]", false},
    {'^', "＾", "＾", "……", "^", false},
    {'_', "＿", "＿", "——", "_", false},
    {'`', "·", "｀", "·", "`", false},
    {'{', "「", "｛", "「", "{", false},
    {'|', "｜", "｜", "｜", "|", false},
    {'}', "」", "｝", "」", "}", false},
    {'~', "～", "～", "～", "~", false},
};

} // namespace

const PunctuationEntry *punctuationEntry(char ascii) {
  auto it =
      std::find_if(std::begin(kPunctuation), std::end(kPunctuation),
                   [ascii](const auto &entry) { return entry.ascii == ascii; });
  return it == std::end(kPunctuation) ? nullptr : it;
}

std::string resolvePunctuation(char ascii, bool fullWidth,
                               bool chinesePunctuation, bool asciiMode,
                               bool &doubleQuoteLeft, bool &singleQuoteLeft) {
  const auto *entry = punctuationEntry(ascii);
  if (!entry)
    return std::string(1, ascii);
  const bool englishPunct = asciiMode || !chinesePunctuation;
  const char *mapped =
      fullWidth ? (englishPunct ? entry->englishFull : entry->full)
                : (englishPunct ? entry->englishHalf : entry->normal);
  if (entry->alternatingQuote && !englishPunct) {
    const std::string_view pair(mapped);
    const size_t first = std::min(firstUtf8Size(pair), pair.size());
    bool &leftNext = ascii == '"' ? doubleQuoteLeft : singleQuoteLeft;
    std::string chosen(leftNext ? pair.substr(0, first) : pair.substr(first));
    leftNext = !leftNext;
    return chosen;
  }
  return mapped;
}

std::string toFullWidthAscii(char ascii) {
  if (ascii == ' ')
    return "\xe3\x80\x80"; // U+3000 IDEOGRAPHIC SPACE
  if (ascii >= 0x21 && ascii <= 0x7e) {
    const uint32_t code = uint32_t(static_cast<unsigned char>(ascii)) + 0xfee0;
    std::string out(3, '\0');
    out[0] = char(0xe0 | (code >> 12));
    out[1] = char(0x80 | ((code >> 6) & 0x3f));
    out[2] = char(0x80 | (code & 0x3f));
    return out;
  }
  return std::string(1, ascii);
}

size_t firstUtf8Size(std::string_view text) {
  if (text.empty())
    return 0;
  const auto byte = static_cast<unsigned char>(text.front());
  return byte < 0x80 ? 1 : byte < 0xe0 ? 2 : byte < 0xf0 ? 3 : 4;
}

size_t previousUtf8Offset(std::string_view text, size_t offset,
                          size_t minOffset) {
  if (offset <= minOffset || text.empty())
    return minOffset;
  size_t pos = std::min(offset, text.size()) - 1;
  while (pos > minOffset && (static_cast<unsigned char>(text[pos]) & 0xc0) == 0x80)
    --pos;
  return pos;
}

size_t candidateArraySize(json_object *array) {
  return array && json_object_is_type(array, json_type_array)
             ? json_object_array_length(array)
             : 0;
}

bool normalizeKeypadKeysym(uint32_t &keysym) {
  // Standard X11 KeySym values (shared by Fcitx5 and IBus).
  if (keysym >= 0xffb0 && keysym <= 0xffb9) { // KP_0..KP_9 -> 0..9
    keysym = 0x0030 + (keysym - 0xffb0);
    return false;
  }
  switch (keysym) {
  case 0xff80: keysym = 0x0020; return false; // KP_Space -> space
  case 0xff89: keysym = 0xff09; return false; // KP_Tab -> Tab
  case 0xff95: keysym = 0xff50; return false; // KP_Home -> Home
  case 0xff9c: keysym = 0xff57; return false; // KP_End -> End
  case 0xff96: keysym = 0xff51; return false; // KP_Left -> Left
  case 0xff98: keysym = 0xff53; return false; // KP_Right -> Right
  case 0xff97: keysym = 0xff52; return false; // KP_Up -> Up
  case 0xff99: keysym = 0xff54; return false; // KP_Down -> Down
  case 0xff9a: keysym = 0xff55; return false; // KP_Prior -> Page_Up
  case 0xff9b: keysym = 0xff56; return false; // KP_Next -> Page_Down
  case 0xff9f: keysym = 0xffff; return false; // KP_Delete -> Delete
  case 0xffab: keysym = 0x002b; return true;  // KP_Add -> plus
  case 0xffad: keysym = 0x002d; return true;  // KP_Subtract -> minus
  case 0xffaa: keysym = 0x002a; return true;  // KP_Multiply -> asterisk
  case 0xffaf: keysym = 0x002f; return true;  // KP_Divide -> slash
  case 0xffae: keysym = 0x002e; return true;  // KP_Decimal -> period
  case 0xffac: keysym = 0x002c; return true;  // KP_Separator -> comma
  case 0xffbd: keysym = 0x003d; return true;  // KP_Equal -> equal
  default: return false;
  }
}

std::string formatModeDescription(bool english, bool traditional,
                                  bool fullWidth, bool chinesePunctuation) {
  return std::string(english ? "英文"
                             : (traditional ? "中文 · 繁体" : "中文 · 简体")) +
         (fullWidth ? " · 全角" : " · 半角") +
         (english || (!fullWidth && !chinesePunctuation) ? " · 英文标点"
                                                         : " · 中文标点");
}

} // namespace wetypex::frontend
