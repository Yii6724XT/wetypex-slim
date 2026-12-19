#include "text_helpers.hpp"
#include <algorithm>
#include <iterator>

namespace wetypex {

namespace {

constexpr PunctuationEntry kPunctuation[] = {
    {' ', "　", "　", " ", " ", 0},
    {'!', "！", "！", "！", "!", 0},
    {'\"', "“”", "＂＂", "“”", "\"\"", 2},
    {'#', "＃", "＃", "#", "#", 0},
    {'$', "＄", "＄", "¥", "$", 0},
    {'%', "％", "％", "%", "%", 0},
    {'&', "＆", "＆", "&", "&", 0},
    {'\'', "‘’", "＇＇", "‘’", "''", 2},
    {'(', "（）", "（）", "（）", "()", 1},
    {')', "）", "）", "）", ")", 0},
    {'*', "＊", "＊", "*", "*", 0},
    {'+', "＋", "＋", "+", "+", 0},
    {',', "，", "，", "，", ",", 0},
    {'-', "－", "－", "-", "-", 0},
    {'.', "。", "．", "。", ".", 0},
    {'/', "／", "／", "/", "/", 0},
    {':', "：", "：", "：", ":", 0},
    {';', "；", "；", "；", ";", 0},
    {'<', "《》", "＜＞", "《》", "<>", 1},
    {'=', "＝", "＝", "=", "=", 0},
    {'>', "》", "＞", "》", ">", 0},
    {'?', "？", "？", "？", "?", 0},
    {'@', "＠", "＠", "@", "@", 0},
    {'[', "［］", "［］", "【】", "[]", 1},
    {'\\', "、", "＼", "、", "\\", 0},
    {']', "］", "］", "】", "]", 0},
    {'^', "＾", "＾", "……", "^", 0},
    {'_', "＿", "＿", "——", "_", 0},
    {'`', "·", "｀", "·", "`", 0},
    {'{', "「」", "｛｝", "「」", "{}", 1},
    {'|', "｜", "｜", "｜", "|", 0},
    {'}', "」", "｝", "」", "}", 0},
    {'~', "～", "～", "～", "~", 0},
};

} // namespace

const PunctuationEntry *punctuationEntry(char ascii) {
  auto it =
      std::find_if(std::begin(kPunctuation), std::end(kPunctuation),
                   [ascii](const auto &entry) { return entry.ascii == ascii; });
  return it == std::end(kPunctuation) ? nullptr : it;
}

size_t firstUtf8Size(std::string_view text) {
  if (text.empty())
    return 0;
  const auto byte = static_cast<unsigned char>(text.front());
  return byte < 0x80 ? 1 : byte < 0xe0 ? 2 : byte < 0xf0 ? 3 : 4;
}

std::pair<std::string, std::string> splitPair(const std::string &text) {
  const auto first = std::min(firstUtf8Size(text), text.size());
  return {text.substr(0, first), text.substr(first)};
}

size_t candidateArraySize(json_object *array) {
  return array && json_object_is_type(array, json_type_array)
             ? json_object_array_length(array)
             : 0;
}

bool bareModifier(const fcitx::Key &key) {
  return key.isModifier() &&
         !(key.states().toInteger() & uint32_t(fcitx::KeyState::SimpleMask) &
           ~fcitx::Key::keySymToStates(key.sym()).toInteger());
}

bool normalizeKeypadSym(fcitx::KeySym &sym) {
  if (sym >= FcitxKey_KP_0 && sym <= FcitxKey_KP_9) {
    sym = fcitx::KeySym(FcitxKey_0 + (sym - FcitxKey_KP_0));
    return false;
  }
  switch (sym) {
  case FcitxKey_KP_Space: sym = FcitxKey_space; return false;
  case FcitxKey_KP_Tab: sym = FcitxKey_Tab; return false;
  case FcitxKey_KP_Home: sym = FcitxKey_Home; return false;
  case FcitxKey_KP_End: sym = FcitxKey_End; return false;
  case FcitxKey_KP_Left: sym = FcitxKey_Left; return false;
  case FcitxKey_KP_Right: sym = FcitxKey_Right; return false;
  case FcitxKey_KP_Up: sym = FcitxKey_Up; return false;
  case FcitxKey_KP_Down: sym = FcitxKey_Down; return false;
  case FcitxKey_KP_Prior: sym = FcitxKey_Page_Up; return false;
  case FcitxKey_KP_Next: sym = FcitxKey_Page_Down; return false;
  case FcitxKey_KP_Delete: sym = FcitxKey_Delete; return false;
  case FcitxKey_KP_Add: sym = FcitxKey_plus; return true;
  case FcitxKey_KP_Subtract: sym = FcitxKey_minus; return true;
  case FcitxKey_KP_Multiply: sym = FcitxKey_asterisk; return true;
  case FcitxKey_KP_Divide: sym = FcitxKey_slash; return true;
  case FcitxKey_KP_Decimal: sym = FcitxKey_period; return true;
  case FcitxKey_KP_Separator: sym = FcitxKey_comma; return true;
  case FcitxKey_KP_Equal: sym = FcitxKey_equal; return true;
  default: return false;
  }
}

} // namespace wetypex
