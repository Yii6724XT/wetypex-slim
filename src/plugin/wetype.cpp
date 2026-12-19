#include "../common/json.hpp"
#include "config.hpp"
#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <csignal>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcitx-utils/capabilityflags.h>
#include <fcitx-utils/event.h>
#include <fcitx-utils/key.h>
#include <fcitx-utils/keysym.h>
#include <fcitx-utils/misc.h>
#include <fcitx-utils/utf8.h>
#include <fcitx/addonfactory.h>
#include <fcitx/addonmanager.h>
#include <fcitx/candidatelist.h>
#include <fcitx/event.h>
#include <fcitx/globalconfig.h>
#include <fcitx/inputcontext.h>
#include <fcitx/inputcontextmanager.h>
#include <fcitx/inputcontextproperty.h>
#include <fcitx/inputmethodengine.h>
#include <fcitx/inputmethodentry.h>
#include <fcitx/inputpanel.h>
#include <fcitx/instance.h>
#include <fcitx/statusarea.h>
#include <fcitx/text.h>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <libime/pinyin/pinyinencoder.h>
#include <map>
#include <optional>
#include <queue>
#include <spawn.h>
#include <string>
#include <string_view>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <tuple>
#include <unistd.h>
#include <utility>
#include <vector>

extern char **environ;

namespace {
using namespace fcitx;

struct PunctuationEntry {
  char ascii;
  const char *full;
  const char *englishFull;
  const char *normal;
  const char *englishHalf;
  uint8_t pairType;
};

static constexpr PunctuationEntry kPunctuation[] = {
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

static const PunctuationEntry *punctuationEntry(char ascii) {
  auto it = std::find_if(std::begin(kPunctuation), std::end(kPunctuation),
                         [ascii](const auto &entry) { return entry.ascii == ascii; });
  return it == std::end(kPunctuation) ? nullptr : it;
}

static size_t firstUtf8Size(std::string_view text) {
  if (text.empty())
    return 0;
  const auto byte = static_cast<unsigned char>(text.front());
  return byte < 0x80 ? 1 : byte < 0xe0 ? 2 : byte < 0xf0 ? 3 : 4;
}

static std::pair<std::string, std::string> splitPair(const std::string &text) {
  const auto first = std::min(firstUtf8Size(text), text.size());
  return {text.substr(0, first), text.substr(first)};
}

static size_t candidateArraySize(json_object *array) {
  return array && json_object_is_type(array, json_type_array)
             ? json_object_array_length(array)
             : 0;
}

static std::string formatPinyinPreedit(const std::string &raw) {
  if (std::any_of(raw.begin(), raw.end(),
                  [](unsigned char c) { return c >= 'A' && c <= 'Z'; }))
    return raw;
  auto begin = std::find_if(raw.begin(), raw.end(), [](unsigned char c) {
    return (c >= 'a' && c <= 'z') || c == '\'';
  });
  if (begin == raw.end())
    return raw;
  const size_t prefixSize = begin - raw.begin();
  std::string input(begin, raw.end());
  if (input.size() < 2 || input.find('\'') != std::string::npos ||
      !std::all_of(input.begin(), input.end(),
                   [](unsigned char c) { return c >= 'a' && c <= 'z'; }))
    return raw;
  auto graph = libime::PinyinEncoder::parseUserPinyin(
      input, libime::PinyinFuzzyFlag::None);
  using Node = libime::SegmentGraphNode;
  std::queue<const Node *> pending;
  std::map<const Node *, const Node *> previous;
  pending.push(&graph.start());
  previous[&graph.start()] = nullptr;
  while (!pending.empty() && !previous.count(&graph.end())) {
    auto *node = pending.front();
    pending.pop();
    for (const auto &next : node->nexts())
      if (!previous.count(&next)) {
        previous[&next] = node;
        pending.push(&next);
      }
  }
  if (!previous.count(&graph.end()))
    return raw;
  std::vector<size_t> boundaries;
  for (auto *node = &graph.end(); node != &graph.start(); node = previous[node])
    boundaries.push_back(node->index());
  std::reverse(boundaries.begin(), boundaries.end());
  if (boundaries.size() < 2)
    return raw;
  std::vector<size_t> displayBoundaries;
  size_t start = 0;
  for (size_t i = 0; i + 1 < boundaries.size(); ++i) {
    auto segment = std::string_view(input).substr(start, boundaries[i] - start);
    if (segment.size() == 1 && segment != "a" && segment != "e" &&
        segment != "o")
      break;
    displayBoundaries.push_back(boundaries[i]);
    start = boundaries[i];
  }
  if (displayBoundaries.empty())
    return raw;
  displayBoundaries.push_back(input.size());
  std::string result = raw.substr(0, prefixSize);
  start = 0;
  for (size_t i = 0; i < displayBoundaries.size(); ++i) {
    if (i)
      result += '\'';
    result.append(input, start, displayBoundaries[i] - start);
    start = displayBoundaries[i];
  }
  return result;
}

static size_t displayCursorForRaw(const std::string &raw,
                                  const std::string &displayed,
                                  size_t rawCursor) {
  rawCursor = std::min(rawCursor, raw.size());
  size_t source = 0, display = 0;
  while (source < rawCursor && display < displayed.size()) {
    if (displayed[display] == '\'' &&
        (source >= raw.size() || raw[source] != '\'')) {
      ++display;
      continue;
    }
    ++source;
    ++display;
  }
  while (display < displayed.size() && displayed[display] == '\'' &&
         (source >= raw.size() || raw[source] != '\''))
    ++display;
  return display;
}

static bool bareModifier(const Key &key) {
  return key.isModifier() &&
         !(key.states().toInteger() & uint32_t(KeyState::SimpleMask) &
           ~Key::keySymToStates(key.sym()).toInteger());
}

struct DeferredKey {
  Key key;
  bool release;
  int time;
};

struct State : InputContextProperty {
  uint64_t id, epoch = 1, seq = 0, applied = 0, revision = 0, inputSeq = 0;
  uint64_t appliedUpdate = 0;
  uint64_t initialPanelDeadline = 0;
  uint64_t initialPanelInputSeq = 0;
  uint64_t cloudPollUntil = 0, lastCloudPoll = 0;
  int candidatePage = 0, candidateCursor = 0;
  wire::Json candidates, cloudFlags;
  std::string preedit;
  size_t cursor = 0;
  std::string displayPreedit;
  size_t displayCursor = 0, editableBegin = 0;
  std::vector<size_t> cursorStops;
  bool doubleQuoteLeft = true, singleQuoteLeft = true;
  bool english = false, fullWidth = false, traditional = false;
  bool languageInitialized = false;
  bool capsLock = false, capsLockFromDisplay = false;
  uint8_t pressedShifts = 0;
  bool selectionPending = false;
  std::vector<DeferredKey> deferredKeys;
  bool active = false;
  Key modifierCandidate;
  TrackableObjectReference<InputContext> ic;
  State(uint64_t n, InputContext &context) : id(n), ic(context.watch()) {}
};

static void clearDisplayState(State *state) {
  state->candidates.reset();
  state->cloudFlags.reset();
  state->displayPreedit.clear();
  state->displayCursor = 0;
  state->editableBegin = 0;
  state->cursorStops.clear();
}

class WeType;

class Word : public CandidateWord {
  WeType *engine_;
  unsigned index_;
  uint64_t revision_;

public:
  Word(WeType *e, std::string text, unsigned index, uint64_t revision)
      : CandidateWord(Text(text)), engine_(e), index_(index),
        revision_(revision) {}
  void select(InputContext *ic) const override;
};

class WeType : public InputMethodEngineV2 {
  Instance *instance_;
  uint64_t nextId_ = 0;
  FactoryFor<State> factory_;
  Connection xkbStateConnection_;
  std::map<uint64_t, TrackableObjectReference<InputContext>> contexts_;
  pid_t child_ = -1;
  int read_ = -1, write_ = -1;
  std::unique_ptr<EventSourceIO> reader_, writer_;
  std::unique_ptr<EventSourceTime> timer_;
  std::unique_ptr<HandlerTableEntry<EventHandler>> languageModifierWatcher_;
  bool ready_ = false, failed_ = false, backendUpdates_ = false;
  uint64_t activity_ = 0;
  uint64_t restartAt_ = 0, restartBackoff_ = 250000;
  bool restartNeedsOpen_ = false;
  std::string inbound_, outbound_;
  pid_t syncChild_ = -1;
  std::vector<pid_t> helperPids_;
  bool replayingKeys_ = false;

  void startProcess(const std::vector<std::string> &args) {
    if (args.empty())
      return;
    std::vector<char *> argv;
    argv.reserve(args.size() + 1);
    for (const auto &arg : args)
      argv.push_back(const_cast<char *>(arg.c_str()));
    argv.push_back(nullptr);
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    pid_t pid = -1;
    if (posix_spawn(&pid, argv[0], &actions, nullptr, argv.data(), environ) == 0 && pid > 0)
      helperPids_.push_back(pid);
    posix_spawn_file_actions_destroy(&actions);
  }

  void reapHelpers() {
    for (auto it = helperPids_.begin(); it != helperPids_.end();) {
      if (waitpid(*it, nullptr, WNOHANG) == *it || errno == ECHILD)
        it = helperPids_.erase(it);
      else
        ++it;
    }
  }
  int pageSize_ = 5;
  bool vertical_ = false, chinesePunctuation_ = true, networkEnabled_ = true;
  wetype_config::WeTypeConfig config_;
  wire::Json engineSettings_;

  using IdentityStamp =
      std::tuple<dev_t, ino_t, off_t, time_t, long, time_t, long>;
  std::optional<IdentityStamp> backendIdentity_;

  static std::filesystem::path configPath() {
    const char *configHome = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
    return (configHome ? std::filesystem::path(configHome)
                       : std::filesystem::path(home ? home : "") / ".config") /
           "fcitx5/wetypex.json";
  }

  static std::filesystem::path runtimeRoot() {
    const char *data = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
    return (data ? std::filesystem::path(data)
                 : std::filesystem::path(home ? home : "") / ".local/share") /
           "fcitx5-wetypex";
  }

  static std::filesystem::path stateDirectory() {
    const char *override = getenv("WETYPE_STATE_DIR");
    return override && *override ? std::filesystem::path(override)
                                 : runtimeRoot() / "state";
  }

  static std::optional<IdentityStamp> identityStamp() {
    const char *directory = getenv("WETYPE_ACCOUNT_STATE_DIR");
    const auto path = (directory ? std::filesystem::path(directory)
                                 : runtimeRoot() / "account") /
                      "identity.json";
    struct stat info{};
    if (stat(path.c_str(), &info) == 0)
      return IdentityStamp{info.st_dev, info.st_ino, info.st_size,
                           info.st_mtim.tv_sec, info.st_mtim.tv_nsec,
                           info.st_ctim.tv_sec, info.st_ctim.tv_nsec};
    if (errno == ENOENT)
      return IdentityStamp{};
    return std::nullopt;
  }

  static bool lockedCaps(
      const std::optional<std::tuple<uint32_t, uint32_t, uint32_t>> &mask) {
    return mask && (std::get<2>(*mask) & uint32_t(KeyState::CapsLock));
  }

  static void setCapsLock(InputContext *ic, State *s, bool locked) {
    if (std::exchange(s->capsLock, locked) != locked && s->english)
      ic->updateUserInterface(UserInterfaceComponent::StatusArea);
  }

  State *state(InputContext *ic) {
    auto *s = ic->propertyFor(&factory_);
    contexts_[s->id] = ic->watch();
    return s;
  }

  bool inlinePreeditEnabled(InputContext *ic) const {
    return *config_.appearance->preeditPosition !=
               wetype_config::PreeditPosition::Candidate &&
           ic->capabilityFlags().test(CapabilityFlag::Preedit) &&
           ic->isPreeditEnabled();
  }

  void startSync() {
    if (syncChild_ > 0 && waitpid(syncChild_, nullptr, WNOHANG) == 0)
      return;
    syncChild_ = -1;
    const char *override = getenv("WETYPE_SYNCD_LAUNCHER");
    std::string launcher = override && *override ? override : WETYPE_SYNCD;
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    char *argv[] = {launcher.data(), nullptr};
    if (posix_spawn(&syncChild_, launcher.c_str(), &actions, nullptr, argv, environ))
      syncChild_ = -1;
    posix_spawn_file_actions_destroy(&actions);
  }

  void stopSync() {
    if (syncChild_ <= 0)
      return;
    kill(syncChild_, SIGTERM);
    while (waitpid(syncChild_, nullptr, 0) < 0 && errno == EINTR) {
    }
    syncChild_ = -1;
  }

  std::string mappedSymbol(State *s, char ascii, bool asciiMode) const {
    const auto *entry = punctuationEntry(ascii);
    if (!entry)
      return std::string(1, ascii);
    if (s->fullWidth)
      return asciiMode || !chinesePunctuation_ ? entry->englishFull : entry->full;
    return asciiMode || !chinesePunctuation_ ? entry->englishHalf : entry->normal;
  }

  bool commitSymbol(InputContext *ic, State *s, char ascii, bool asciiMode) {
    const auto *entry = punctuationEntry(ascii);
    if (!entry)
      return false;
    std::string mapped = mappedSymbol(s, ascii, asciiMode);
    auto [left, right] = splitPair(mapped);
    if (entry->pairType == 2 && !asciiMode && chinesePunctuation_ && !right.empty()) {
      bool &leftNext = ascii == '"' ? s->doubleQuoteLeft : s->singleQuoteLeft;
      ic->commitString(leftNext ? left : right);
      leftNext = !leftNext;
    } else if (entry->pairType && !right.empty()) {
      ic->commitString(left);
    } else {
      ic->commitString(mapped);
    }
    return true;
  }

  static void storeSettings(json_object *json) {
    const auto path = configPath();
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    if (error)
      return;
    auto temporary = path;
    temporary += ".tmp";
    const auto payload = wire::dump(json) + "\n";
    int fd = open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0)
      return;
    size_t offset = 0;
    while (offset < payload.size()) {
      ssize_t written = write(fd, payload.data() + offset, payload.size() - offset);
      if (written < 0 && errno == EINTR)
        continue;
      if (written <= 0) {
        close(fd);
        unlink(temporary.c_str());
        return;
      }
      offset += size_t(written);
    }
    bool ok = fsync(fd) == 0 && close(fd) == 0 &&
              rename(temporary.c_str(), path.c_str()) == 0;
    if (!ok)
      unlink(temporary.c_str());
    else
      chmod(path.c_str(), 0600);
  }

  void reloadSettings() {
    std::ifstream f(configPath());
    std::string bytes(16385, '\0');
    f.read(bytes.data(), bytes.size());
    bytes.resize(f.gcount());
    auto j = bytes.size() > 16384 ? wire::Json{} : wire::parse(bytes);
    auto boolSetting = [&](const char *name, bool fallback) {
      auto *value = wire::get(j.get(), name);
      return value ? bool(json_object_get_boolean(value)) : fallback;
    };
    pageSize_ = std::clamp(int(wire::number(j.get(), "page_size", 5)), 3, 9);
    vertical_ = json_object_get_boolean(wire::get(j.get(), "vertical"));
    chinesePunctuation_ = boolSetting("chinese_punctuation", true);
    networkEnabled_ = !json_object_get_boolean(wire::get(j.get(), "standalone"));

    auto *input = config_.input.mutableValue();
    input->smartInput.setValue(boolSetting("smart_input", true));
    input->emojiRecommend.setValue(boolSetting("emoji_recommend", true));
    input->normalEmoji.setValue(boolSetting("normal_emoji", true));
    input->kaomoji.setValue(boolSetting("kaomoji", true));
    input->symbolEmoji.setValue(boolSetting("symbol_emoji", true));
    input->chinesePunctuation.setValue(chinesePunctuation_);
    input->defaultLanguage.setValue(
        wire::str(j.get(), "default_language") == "english"
            ? wetype_config::DefaultLanguage::English
            : wetype_config::DefaultLanguage::Chinese);
    input->fuzzyNl.setValue(boolSetting("fuzzy_nl", false));
    input->fuzzyRl.setValue(boolSetting("fuzzy_rl", false));
    input->fuzzyHf.setValue(boolSetting("fuzzy_hf", false));
    input->fuzzyGk.setValue(boolSetting("fuzzy_gk", false));
    input->fuzzyAnAng.setValue(boolSetting("fuzzy_an_ang", false));
    input->fuzzyIanIang.setValue(boolSetting("fuzzy_ian_iang", false));
    input->fuzzyUanUang.setValue(boolSetting("fuzzy_uan_uang", false));
    input->fuzzyCCh.setValue(boolSetting("fuzzy_c_ch", false));
    input->fuzzySSh.setValue(boolSetting("fuzzy_s_sh", false));
    input->fuzzyZZh.setValue(boolSetting("fuzzy_z_zh", false));
    input->fuzzyHuiFei.setValue(boolSetting("fuzzy_hui_fei", false));
    input->fuzzyEnEng.setValue(boolSetting("fuzzy_en_eng", false));
    input->fuzzyInIng.setValue(boolSetting("fuzzy_in_ing", false));
    input->fuzzyOnOng.setValue(boolSetting("fuzzy_on_ong", false));
    input->fuzzyHuangWang.setValue(boolSetting("fuzzy_huang_wang", false));
    input->fuzzyUnOng.setValue(boolSetting("fuzzy_un_ong", false));
    input->fuzzyUnIong.setValue(boolSetting("fuzzy_un_iong", false));
    input->fuzzyAnAi.setValue(boolSetting("fuzzy_an_ai", false));
    input->fuzzyEngOng.setValue(boolSetting("fuzzy_eng_ong", false));
    input->cloudCandidates.setValue(boolSetting("cloud_candidates", true));
    input->standalone.setValue(!networkEnabled_);

    auto *appearance = config_.appearance.mutableValue();
    appearance->pageSize.setValue(pageSize_);
    appearance->vertical.setValue(vertical_);
    appearance->preeditPosition.setValue(
        wire::str(j.get(), "preedit_position") == "candidate"
            ? wetype_config::PreeditPosition::Candidate
            : wetype_config::PreeditPosition::Client);

    auto *shortcuts = config_.shortcuts.mutableValue();
    shortcuts->shiftSwitch.setValue(boolSetting("shift_switch", true));
    shortcuts->ctrlSwitch.setValue(boolSetting("ctrl_switch", false));
    shortcuts->halfFull.setValue(boolSetting("half_full_switch", false));
    shortcuts->traditionalSwitch.setValue(boolSetting("traditional_switch", false));
    auto loadKeys = [&](auto &option, const char *name) {
      auto *value = wire::get(j.get(), name);
      if (value && json_object_is_type(value, json_type_string))
        option.setValue(Key::keyListFromString(wire::str(j.get(), name)));
      else
        option.reset();
      auto keys = *option;
      for (auto &key : keys)
        key = key.normalize();
      option.setValue(std::move(keys));
    };
    loadKeys(shortcuts->languageSwitchKeys, "language_switch_keys");
    loadKeys(shortcuts->halfFullKeys, "half_full_keys");
    loadKeys(shortcuts->traditionalSwitchKeys, "traditional_switch_keys");

    auto *devices = config_.devices.mutableValue();
    devices->clipboardSync.setValue(boolSetting("device_clipboard_sync", false));
    devices->dictionarySync.setValue(boolSetting("device_dictionary_sync", false));
    devices->phraseSync.setValue(boolSetting("device_phrase_sync", false));

    for (const char *key : {"page_size", "vertical", "preedit_position",
                            "chinese_punctuation"})
      if (j && json_object_is_type(j.get(), json_type_object))
        json_object_object_del(j.get(), key);
    engineSettings_ = std::move(j);
  }

  void saveNativeConfig() {
    const auto path = configPath();
    std::ifstream oldFile(path);
    std::string oldBytes((std::istreambuf_iterator<char>(oldFile)), {});
    auto json = wire::parse(oldBytes);
    if (!json || !json_object_is_type(json.get(), json_type_object))
      json = wire::object();
    const auto &input = *config_.input;
    wire::put(json.get(), "smart_input", bool(*input.smartInput));
    wire::put(json.get(), "emoji_recommend", bool(*input.emojiRecommend));
    wire::put(json.get(), "normal_emoji", bool(*input.normalEmoji));
    wire::put(json.get(), "kaomoji", bool(*input.kaomoji));
    wire::put(json.get(), "symbol_emoji", bool(*input.symbolEmoji));
    wire::put(json.get(), "chinese_punctuation", bool(*input.chinesePunctuation));
    wire::put(json.get(), "cloud_candidates", bool(*input.cloudCandidates));
    wire::put(json.get(), "standalone", bool(*input.standalone));
    wire::put(json.get(), "default_language",
              std::string(*input.defaultLanguage ==
                                  wetype_config::DefaultLanguage::English
                              ? "english"
                              : "chinese"));
    wire::put(json.get(), "fuzzy_nl", bool(*input.fuzzyNl));
    wire::put(json.get(), "fuzzy_rl", bool(*input.fuzzyRl));
    wire::put(json.get(), "fuzzy_hf", bool(*input.fuzzyHf));
    wire::put(json.get(), "fuzzy_gk", bool(*input.fuzzyGk));
    wire::put(json.get(), "fuzzy_an_ang", bool(*input.fuzzyAnAng));
    wire::put(json.get(), "fuzzy_ian_iang", bool(*input.fuzzyIanIang));
    wire::put(json.get(), "fuzzy_uan_uang", bool(*input.fuzzyUanUang));
    wire::put(json.get(), "fuzzy_c_ch", bool(*input.fuzzyCCh));
    wire::put(json.get(), "fuzzy_s_sh", bool(*input.fuzzySSh));
    wire::put(json.get(), "fuzzy_z_zh", bool(*input.fuzzyZZh));
    wire::put(json.get(), "fuzzy_hui_fei", bool(*input.fuzzyHuiFei));
    wire::put(json.get(), "fuzzy_en_eng", bool(*input.fuzzyEnEng));
    wire::put(json.get(), "fuzzy_in_ing", bool(*input.fuzzyInIng));
    wire::put(json.get(), "fuzzy_on_ong", bool(*input.fuzzyOnOng));
    wire::put(json.get(), "fuzzy_huang_wang", bool(*input.fuzzyHuangWang));
    wire::put(json.get(), "fuzzy_un_ong", bool(*input.fuzzyUnOng));
    wire::put(json.get(), "fuzzy_un_iong", bool(*input.fuzzyUnIong));
    wire::put(json.get(), "fuzzy_an_ai", bool(*input.fuzzyAnAi));
    wire::put(json.get(), "fuzzy_eng_ong", bool(*input.fuzzyEngOng));

    const auto &appearance = *config_.appearance;
    wire::put(json.get(), "page_size", int64_t(*appearance.pageSize));
    wire::put(json.get(), "vertical", bool(*appearance.vertical));
    wire::put(json.get(), "preedit_position",
              std::string(*appearance.preeditPosition ==
                                  wetype_config::PreeditPosition::Candidate
                              ? "candidate"
                              : "client"));

    const auto &shortcuts = *config_.shortcuts;
    wire::put(json.get(), "shift_switch", bool(*shortcuts.shiftSwitch));
    wire::put(json.get(), "ctrl_switch", bool(*shortcuts.ctrlSwitch));
    wire::put(json.get(), "half_full_switch", bool(*shortcuts.halfFull));
    wire::put(json.get(), "traditional_switch", bool(*shortcuts.traditionalSwitch));
    wire::put(json.get(), "language_switch_keys",
              Key::keyListToString(*shortcuts.languageSwitchKeys));
    wire::put(json.get(), "half_full_keys",
              Key::keyListToString(*shortcuts.halfFullKeys));
    wire::put(json.get(), "traditional_switch_keys",
              Key::keyListToString(*shortcuts.traditionalSwitchKeys));

    const auto &devices = *config_.devices;
    wire::put(json.get(), "device_clipboard_sync", bool(*devices.clipboardSync));
    wire::put(json.get(), "device_dictionary_sync", bool(*devices.dictionarySync));
    wire::put(json.get(), "device_phrase_sync", bool(*devices.phraseSync));

    storeSettings(json.get());
    reloadSettings();
  }

  bool frontendOnly(const wetype_config::WeTypeConfig &before) const {
    if (before == config_ || child_ <= 0 || failed_ ||
        !backendIdentity_ || backendIdentity_ != identityStamp())
      return false;
    auto copy = config_;
    copy.appearance.mutableValue()->pageSize.setValue(*before.appearance->pageSize);
    copy.appearance.mutableValue()->vertical.setValue(*before.appearance->vertical);
    copy.appearance.mutableValue()->preeditPosition.setValue(
        *before.appearance->preeditPosition);
    copy.input.mutableValue()->chinesePunctuation.setValue(
        *before.input->chinesePunctuation);
    copy.input.mutableValue()->defaultLanguage.setValue(
        *before.input->defaultLanguage);
    copy.shortcuts.mutableValue()->shiftSwitch.setValue(
        *before.shortcuts->shiftSwitch);
    copy.shortcuts.mutableValue()->ctrlSwitch.setValue(
        *before.shortcuts->ctrlSwitch);
    copy.shortcuts.mutableValue()->languageSwitchKeys.setValue(
        *before.shortcuts->languageSwitchKeys);
    copy.shortcuts.mutableValue()->halfFull.setValue(*before.shortcuts->halfFull);
    copy.shortcuts.mutableValue()->halfFullKeys.setValue(
        *before.shortcuts->halfFullKeys);
    copy.shortcuts.mutableValue()->traditionalSwitch.setValue(
        *before.shortcuts->traditionalSwitch);
    copy.shortcuts.mutableValue()->traditionalSwitchKeys.setValue(
        *before.shortcuts->traditionalSwitchKeys);
    return copy == before;
  }

  void refreshPresentation() {
    for (auto &[id, ref] : contexts_) {
      if (auto *ic = ref.get(); ic && ic->hasFocus()) {
        auto *s = ic->propertyFor(&factory_);
        if (!s->active || ic->capabilityFlags().test(CapabilityFlag::Password))
          continue;
        updateCandidates(ic, s);
        panel(ic, s);
        ic->updateUserInterface(UserInterfaceComponent::StatusArea);
      }
    }
  }

  void applyDeviceFunctions() {
    std::ifstream input(stateDirectory() / "sync-state.json");
    std::string bytes((std::istreambuf_iterator<char>(input)), {});
    auto st = wire::parse(bytes);
    auto group = wire::number(st.get(), "group_id");
    if (group <= 0)
      return;
    const auto &devices = *config_.devices;
    uint64_t mask =
        (uint64_t(wire::number(st.get(), "func_switch")) & ~uint64_t(7)) |
        (*devices.clipboardSync ? 1 : 0) | (*devices.phraseSync ? 2 : 0) |
        (*devices.dictionarySync ? 4 : 0);
    startProcess({WETYPE_ACCOUNT_TOOL, "set-functions", std::to_string(group),
                  std::to_string(mask)});
  }

  void panel(InputContext *ic, State *s) {
    if (s->selectionPending && s->seq > s->applied && !failed_) {
      s->initialPanelDeadline = 0;
      return;
    }
    const bool inlinePreedit = inlinePreeditEnabled(ic);
    const bool pendingSpelling =
        !s->preedit.empty() && s->inputSeq > s->applied && !failed_;
    const auto candidates = ic->inputPanel().candidateList();
    const bool keepCandidates =
        pendingSpelling && candidates && candidates->size();
    if (keepCandidates) {
      s->initialPanelDeadline = 0;
      if (inlinePreedit) {
        const bool nativeSpelling = !s->displayPreedit.empty();
        const auto &spelling = nativeSpelling ? s->displayPreedit : s->preedit;
        Text text(spelling);
        text.setCursor(std::min(spelling.size(),
                                nativeSpelling ? s->displayCursor : s->cursor));
        ic->inputPanel().setClientPreedit(text);
        ic->updatePreedit();
      }
      return;
    }
    if (pendingSpelling && !inlinePreedit &&
        s->initialPanelInputSeq != s->inputSeq) {
      const auto time = now(CLOCK_MONOTONIC);
      if (!s->initialPanelDeadline) {
        s->initialPanelDeadline = time + 16000;
        if (timer_) {
          timer_->setAccuracy(1000);
          timer_->setTime(std::min(timer_->time(), s->initialPanelDeadline));
        }
      }
      if (time < s->initialPanelDeadline)
        return;
      s->initialPanelInputSeq = s->inputSeq;
      s->initialPanelDeadline = 0;
    } else {
      s->initialPanelDeadline = 0;
    }
    ic->inputPanel().setAuxUp(Text());
    const std::string displayed =
        !s->displayPreedit.empty() ? s->displayPreedit
        : !pendingSpelling         ? formatPinyinPreedit(s->preedit)
                                   : s->preedit;
    Text text;
    if (!displayed.empty()) {
      text.append(displayed, TextFormatFlag::NoFlag);
      text.setCursor(!s->displayPreedit.empty()
                         ? std::min(s->displayCursor, displayed.size())
                         : displayCursorForRaw(s->preedit, displayed, s->cursor));
    }
    ic->inputPanel().setClientPreedit(inlinePreedit ? text : Text());
    ic->inputPanel().setPreedit(inlinePreedit ? Text() : text);
    Text status;
    if (!displayed.empty() && (failed_ || !ready_))
      status.append(failed_ ? "WeTypeX 核心正在恢复…" : "WeTypeX 核心启动中…");
    ic->inputPanel().setAuxDown(status);
    if (s->preedit.empty())
      ic->inputPanel().setCandidateList(nullptr);
    ic->updatePreedit();
    ic->updateUserInterface(UserInterfaceComponent::InputPanel);
  }

  void stop() {
    reader_.reset();
    writer_.reset();
    if (read_ >= 0)
      close(read_);
    if (write_ >= 0)
      close(write_);
    read_ = write_ = -1;
    if (child_ > 0) {
      kill(child_, SIGKILL);
      while (waitpid(child_, nullptr, 0) < 0 && errno == EINTR) {
      }
      child_ = -1;
    }
    ready_ = false;
    backendUpdates_ = false;
    restartAt_ = 0;
    outbound_.clear();
    inbound_.clear();
  }

  void scheduleRestart() {
    restartAt_ = now(CLOCK_MONOTONIC) + restartBackoff_;
    restartBackoff_ = std::min<uint64_t>(restartBackoff_ * 2, 30000000);
  }

  void fail() {
    stop();
    failed_ = true;
    restartNeedsOpen_ = true;
    scheduleRestart();
    invalidateSessions();
  }

  void invalidateSessions() {
    restartNeedsOpen_ = true;
    for (auto &[id, ref] : contexts_) {
      if (auto *ic = ref.get()) {
        auto *s = ic->propertyFor(&factory_);
        s->pressedShifts = 0;
        ++s->epoch;
        s->seq = s->applied = s->inputSeq = 0;
        s->initialPanelInputSeq = 0;
        s->appliedUpdate = 0;
        s->initialPanelDeadline = 0;
        s->selectionPending = false;
        s->deferredKeys.clear();
        s->modifierCandidate = Key();
        s->preedit.clear();
        s->cursor = 0;
        clearDisplayState(s);
        s->cloudPollUntil = 0;
        if (s->active) {
          ic->inputPanel().reset();
          if (ic->hasFocus())
            panel(ic, s);
        }
      }
    }
  }

  bool start() {
    if (child_ > 0)
      return true;
    int to[2], from[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, to) < 0)
      return false;
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, from) < 0) {
      close(to[0]);
      close(to[1]);
      return false;
    }
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, to[0], STDIN_FILENO);
    posix_spawn_file_actions_adddup2(&actions, from[1], STDOUT_FILENO);
    posix_spawn_file_actions_addclose(&actions, to[1]);
    posix_spawn_file_actions_addclose(&actions, from[0]);
    const char *override = getenv("WETYPE_BACKEND_LAUNCHER");
    std::string launcher = override ? override : WETYPE_LAUNCHER;
    char *argv[] = {launcher.data(), nullptr};
    const auto identity = identityStamp();
    int result = posix_spawn(&child_, launcher.c_str(), &actions, nullptr, argv, environ);
    posix_spawn_file_actions_destroy(&actions);
    close(to[0]);
    close(from[1]);
    if (result) {
      close(to[1]);
      close(from[0]);
      child_ = -1;
      return false;
    }
    backendIdentity_ = identity;
    write_ = to[1];
    read_ = from[0];
    fcntl(write_, F_SETFL, fcntl(write_, F_GETFL) | O_NONBLOCK);
    fcntl(read_, F_SETFL, fcntl(read_, F_GETFL) | O_NONBLOCK);
    failed_ = false;
    restartAt_ = 0;
    activity_ = now(CLOCK_MONOTONIC);
    reader_ = instance_->eventLoop().addIOEvent(
        read_, IOEventFlag::In, [this](auto *, int fd, auto) {
          char buf[8192];
          for (;;) {
            ssize_t n = read(fd, buf, sizeof(buf));
            if (n > 0) {
              inbound_.append(buf, n);
              if (inbound_.size() > 1048576) {
                fail();
                return true;
              }
            } else if (n == 0) {
              fail();
              return true;
            } else if (errno == EINTR) {
              continue;
            } else if (errno == EAGAIN) {
              break;
            } else {
              fail();
              return true;
            }
          }
          for (;;) {
            auto end = inbound_.find('\n');
            if (end == std::string::npos)
              break;
            auto line = inbound_.substr(0, end);
            inbound_.erase(0, end + 1);
            receive(line);
          }
          return true;
        });
    writer_ = instance_->eventLoop().addIOEvent(
        write_, IOEventFlag::Out, [this](auto *, int, auto) {
          flush();
          return true;
        });
    writer_->setEnabled(false);
    return true;
  }

  void flush() {
    while (!outbound_.empty() && write_ >= 0) {
      ssize_t n = ::send(write_, outbound_.data(), outbound_.size(), MSG_NOSIGNAL);
      if (n > 0)
        outbound_.erase(0, n);
      else if (n < 0 && errno == EINTR)
        continue;
      else if (n < 0 && errno == EAGAIN)
        break;
      else {
        fail();
        return;
      }
    }
    if (writer_)
      writer_->setEnabled(!outbound_.empty());
  }

  bool send(InputContext *ic, const char *op, const std::string &key = "",
            int index = 0, int64_t revision = -1, int64_t cursor = -1,
            const std::string &mapped = {}) {
    auto *s = state(ic);
    if (std::string_view(op) != "poll")
      s->candidatePage = s->candidateCursor = 0;
    if (std::string_view(op) != "select" && std::string_view(op) != "poll") {
      s->selectionPending = false;
      s->deferredKeys.clear();
    }
    if (child_ <= 0 && !start()) {
      failed_ = true;
      scheduleRestart();
      panel(ic, s);
      return false;
    }
    auto json = wire::object();
    wire::put(json.get(), "session", int64_t(s->id));
    wire::put(json.get(), "seq", int64_t(++s->seq));
    if (std::string_view(op) == "key" || std::string_view(op) == "backspace" ||
        std::string_view(op) == "delete" || std::string_view(op) == "move" ||
        std::string_view(op) == "reconfigure")
      s->inputSeq = s->seq;
    wire::put(json.get(), "epoch", int64_t(s->epoch));
    wire::put(json.get(), "op", std::string(op));
    wire::put(json.get(), "candidate_updates", true);
    wire::put(json.get(), "key", key);
    wire::put(json.get(), "index", int64_t(index));
    wire::put(json.get(), "revision", revision);
    wire::put(json.get(), "cursor", cursor);
    wire::put(json.get(), "mapped", mapped);
    wire::put(json.get(), "pair_cursor", int64_t(-1));
    wire::put(json.get(), "chinese_punctuation", int64_t(chinesePunctuation_));
    const auto &inputConfig = *config_.input;
    wire::put(json.get(), "cloud_candidates", bool(*inputConfig.cloudCandidates));
    wire::put(json.get(), "smart_input", bool(*inputConfig.smartInput));
    wire::put(json.get(), "emoji_recommend", bool(*inputConfig.emojiRecommend));
    wire::put(json.get(), "normal_emoji", bool(*inputConfig.normalEmoji));
    wire::put(json.get(), "kaomoji", bool(*inputConfig.kaomoji));
    wire::put(json.get(), "symbol_emoji", bool(*inputConfig.symbolEmoji));
    wire::put(json.get(), "fuzzy_nl", bool(*inputConfig.fuzzyNl));
    wire::put(json.get(), "fuzzy_rl", bool(*inputConfig.fuzzyRl));
    wire::put(json.get(), "fuzzy_hf", bool(*inputConfig.fuzzyHf));
    wire::put(json.get(), "fuzzy_gk", bool(*inputConfig.fuzzyGk));
    wire::put(json.get(), "fuzzy_an_ang", bool(*inputConfig.fuzzyAnAng));
    wire::put(json.get(), "fuzzy_ian_iang", bool(*inputConfig.fuzzyIanIang));
    wire::put(json.get(), "fuzzy_uan_uang", bool(*inputConfig.fuzzyUanUang));
    wire::put(json.get(), "fuzzy_c_ch", bool(*inputConfig.fuzzyCCh));
    wire::put(json.get(), "fuzzy_s_sh", bool(*inputConfig.fuzzySSh));
    wire::put(json.get(), "fuzzy_z_zh", bool(*inputConfig.fuzzyZZh));
    wire::put(json.get(), "fuzzy_hui_fei", bool(*inputConfig.fuzzyHuiFei));
    wire::put(json.get(), "fuzzy_en_eng", bool(*inputConfig.fuzzyEnEng));
    wire::put(json.get(), "fuzzy_in_ing", bool(*inputConfig.fuzzyInIng));
    wire::put(json.get(), "fuzzy_on_ong", bool(*inputConfig.fuzzyOnOng));
    wire::put(json.get(), "fuzzy_huang_wang", bool(*inputConfig.fuzzyHuangWang));
    wire::put(json.get(), "fuzzy_un_ong", bool(*inputConfig.fuzzyUnOng));
    wire::put(json.get(), "fuzzy_un_iong", bool(*inputConfig.fuzzyUnIong));
    wire::put(json.get(), "fuzzy_an_ai", bool(*inputConfig.fuzzyAnAi));
    wire::put(json.get(), "fuzzy_eng_ong", bool(*inputConfig.fuzzyEngOng));
    wire::put(json.get(), "traditional", int64_t(s->traditional));
    outbound_ += wire::dump(json.get()) + '\n';
    if (outbound_.size() > 262144) {
      fail();
      return false;
    }
    const std::string_view operation(op);
    if (operation == "select" || operation == "punctuation" ||
        operation == "raw" || operation == "reconfigure")
      s->selectionPending = true;
    activity_ = now(CLOCK_MONOTONIC);
    flush();
    return child_ > 0 && write_ >= 0;
  }

  void replayDeferredKeys(InputContext *ic, std::vector<DeferredKey> keys) {
    auto ref = ic->watch();
    ScopedRestore<bool> restoreReplay(replayingKeys_);
    replayingKeys_ = true;
    for (const auto &item : keys) {
      auto *target = ref.get();
      if (!target || !target->hasFocus() ||
          !target->propertyFor(&factory_)->active ||
          target->capabilityFlags().test(CapabilityFlag::Password))
        break;
      KeyEvent event(target, item.key, item.release, item.time);
      if (!target->keyEvent(event))
        target->forwardKey(item.key, item.release, item.time);
    }
  }

  void receive(const std::string &line) {
    auto j = wire::parse(line);
    if (!j)
      return;
    if (wire::str(j.get(), "event") == "ready") {
      ready_ = true;
      backendUpdates_ = wire::number(j.get(), "candidate_updates", 0);
      failed_ = false;
      restartBackoff_ = 250000;
      activity_ = now(CLOCK_MONOTONIC);
      if (restartNeedsOpen_) {
        restartNeedsOpen_ = false;
        for (auto &[id, ref] : contexts_)
          if (auto *ic = ref.get();
              ic && ic->hasFocus() && ic->propertyFor(&factory_)->active &&
              !ic->capabilityFlags().test(CapabilityFlag::Password))
            send(ic, "open");
      }
      return;
    }
    auto id = wire::number(j.get(), "session");
    auto it = contexts_.find(id);
    if (it == contexts_.end())
      return;
    auto *ic = it->second.get();
    if (!ic) {
      contexts_.erase(it);
      return;
    }
    auto *s = state(ic);
    auto seq = uint64_t(wire::number(j.get(), "seq"));
    auto respEpoch = uint64_t(wire::number(j.get(), "epoch"));
    const auto update = uint64_t(wire::number(j.get(), "update_id"));
    const bool pushed = wire::str(j.get(), "event") == "update";
    if (respEpoch != s->epoch || seq < s->applied || seq > s->seq ||
        (seq == s->applied && (!pushed || update <= s->appliedUpdate)))
      return;
    s->applied = seq;
    s->appliedUpdate = update;
    activity_ = now(CLOCK_MONOTONIC);
    if (!s->active || !ic->hasFocus() ||
        ic->capabilityFlags().test(CapabilityFlag::Password))
      return;

    auto *commits = wire::get(j.get(), "commits");
    if (commits && json_object_is_type(commits, json_type_array))
      for (size_t i = 0; i < json_object_array_length(commits); ++i) {
        auto *v = json_object_array_get_idx(commits, i);
        if (json_object_is_type(v, json_type_string))
          ic->commitString(json_object_get_string(v));
      }
    if (seq != s->seq)
      return;
    s->selectionPending = false;
    s->preedit = wire::str(j.get(), "preedit");
    s->cursor = std::min<size_t>(
        std::max<int64_t>(0, wire::number(j.get(), "cursor", s->preedit.size())),
        s->preedit.size());
    s->editableBegin = std::min<size_t>(
        std::max<int64_t>(0, wire::number(j.get(), "editable_begin")),
        s->preedit.size());
    s->displayPreedit = wire::str(j.get(), "display_preedit");
    s->displayCursor = std::min<size_t>(
        std::max<int64_t>(0, wire::number(j.get(), "display_cursor")),
        s->displayPreedit.size());
    s->cursorStops.clear();
    auto *cursorStops = wire::get(j.get(), "cursor_stops");
    if (cursorStops && json_object_is_type(cursorStops, json_type_array))
      for (size_t i = 0; i < json_object_array_length(cursorStops); ++i) {
        auto *value = json_object_array_get_idx(cursorStops, i);
        if (json_object_is_type(value, json_type_int)) {
          const auto stop = json_object_get_int64(value);
          if (stop >= 0 && size_t(stop) <= s->preedit.size() &&
              (s->cursorStops.empty() || size_t(stop) > s->cursorStops.back()))
            s->cursorStops.push_back(size_t(stop));
        }
      }
    s->candidates.reset(json_object_get(wire::get(j.get(), "candidates")));
    s->cloudFlags.reset(json_object_get(wire::get(j.get(), "cloud")));
    s->revision = uint64_t(wire::number(j.get(), "revision"));
    updateCandidates(ic, s);
    panel(ic, s);
    auto deferred = std::move(s->deferredKeys);
    s->deferredKeys.clear();
    replayDeferredKeys(ic, std::move(deferred));
  }

  template <typename T> struct ScopedRestore {
    T &value;
    T previous;
    explicit ScopedRestore(T &target) : value(target), previous(target) {}
    ScopedRestore(const ScopedRestore &) = delete;
    ScopedRestore &operator=(const ScopedRestore &) = delete;
    ~ScopedRestore() { value = previous; }
  };

  void updateCandidates(InputContext *ic, State *s) {
    auto *candidates = s->candidates.get();
    auto *cloudFlags = s->cloudFlags.get();
    const int count = int(std::min<size_t>(50, candidateArraySize(candidates)));
    auto list = std::make_unique<CommonCandidateList>();
    list->setPageSize(pageSize_);
    list->setCursorPositionAfterPaging(CursorPositionAfterPaging::ResetToFirst);
    list->setSelectionKey(Key::keyListFromString("1 2 3 4 5 6 7 8 9"));
    list->setLayoutHint(vertical_ ? CandidateLayoutHint::Vertical
                                  : CandidateLayoutHint::Horizontal);
    if (!s->preedit.empty()) {
      for (int i = 0; i < count; ++i) {
        auto *v = json_object_array_get_idx(candidates, i);
        if (!json_object_is_type(v, json_type_string) || !json_object_get_string_len(v))
          continue;
        std::string display;
        if (candidateArraySize(cloudFlags) > size_t(i) &&
            json_object_get_boolean(json_object_array_get_idx(cloudFlags, i)))
          display += "☁";
        display.append(json_object_get_string(v), json_object_get_string_len(v));
        list->append<Word>(this, std::move(display), unsigned(i), s->revision);
      }
    }
    if (list->totalSize()) {
      s->candidatePage =
          std::clamp(s->candidatePage, 0, std::max(0, list->totalPages() - 1));
      const int pageBegin = s->candidatePage * pageSize_;
      const int pageEnd = std::min(pageBegin + pageSize_, list->totalSize());
      s->candidateCursor =
          std::clamp(s->candidateCursor, pageBegin, std::max(pageBegin, pageEnd - 1));
      list->setPage(s->candidatePage);
      list->setGlobalCursorIndex(s->candidateCursor);
      ic->inputPanel().setCandidateList(std::move(list));
    } else {
      ic->inputPanel().setCandidateList(nullptr);
    }
  }

  bool deferUntilCandidates(State *s, KeyEvent &event) {
    if (s->inputSeq <= s->applied)
      return false;
    s->deferredKeys.push_back({event.rawKey(), event.isRelease(), event.time()});
    s->selectionPending = true;
    event.filterAndAccept();
    return true;
  }

  static bool firstCandidateMatchesSpelling(const State *s) {
    if (s->candidateCursor || !candidateArraySize(s->candidates.get()))
      return false;
    auto *word = json_object_array_get_idx(s->candidates.get(), 0);
    return json_object_is_type(word, json_type_string) &&
           size_t(json_object_get_string_len(word)) == s->preedit.size() &&
           !strcasecmp(json_object_get_string(word), s->preedit.c_str());
  }

  void moveHorizontalCandidate(CommonCandidateList &list, bool next) const {
    const int pageBegin = list.currentPage() * pageSize_;
    const int pageEnd = std::min(pageBegin + pageSize_, list.totalSize());
    if (next && list.globalCursorIndex() + 1 < pageEnd)
      list.nextCandidate();
    else if (next && list.hasNext())
      list.next();
    else if (!next && list.globalCursorIndex() > pageBegin)
      list.prevCandidate();
    else if (!next && list.hasPrev()) {
      list.prev();
      const int prevEnd =
          std::min((list.currentPage() + 1) * pageSize_, list.totalSize());
      list.setGlobalCursorIndex(std::max(0, prevEnd - 1));
    }
  }

  bool languageSwitchKey(const Key &key) const {
    if (bareModifier(key)) {
      if (key.sym() == FcitxKey_Shift_L || key.sym() == FcitxKey_Shift_R)
        return *config_.shortcuts->shiftSwitch;
      if (key.sym() == FcitxKey_Control_L || key.sym() == FcitxKey_Control_R)
        return *config_.shortcuts->ctrlSwitch;
    }
    return key.checkKeyList(*config_.shortcuts->languageSwitchKeys);
  }

  bool compositionShortcutKey(const Key &key) const {
    return key.checkKeyList(instance_->globalConfig().defaultPrevPage()) ||
           key.checkKeyList(instance_->globalConfig().defaultNextPage()) ||
           key.checkKeyList(instance_->globalConfig().defaultPrevCandidate()) ||
           key.checkKeyList(instance_->globalConfig().defaultNextCandidate());
  }

  std::string modeDescription(const State *s) const {
    return std::string(s->english ? (s->capsLock ? "英文 · 大写锁定" : "英文")
                                  : (s->traditional ? "中文 · 繁体" : "中文 · 简体")) +
           (s->fullWidth ? " · 全角" : " · 半角") +
           (s->english || (!s->fullWidth && !chinesePunctuation_)
                ? " · 英文标点"
                : " · 中文标点");
  }

  void modeChanged(InputContext *ic, State *s, bool notify = true) {
    ic->updateUserInterface(UserInterfaceComponent::StatusArea);
    if (notify && s->active && ic->hasFocus() &&
        !ic->capabilityFlags().test(CapabilityFlag::Password))
      instance_->showCustomInputMethodInformation(ic, modeDescription(s));
  }

  void switchLanguage(InputContext *ic, State *s) {
    if (!s->preedit.empty() || s->inputSeq > s->applied) {
      if (send(ic, "raw")) {
        s->selectionPending = true;
      } else {
        if (!s->preedit.empty())
          ic->commitString(s->preedit);
        ++s->epoch;
        s->selectionPending = false;
        s->deferredKeys.clear();
        s->preedit.clear();
        s->cursor = 0;
        clearDisplayState(s);
      }
    } else {
      s->preedit.clear();
      s->cursor = 0;
      clearDisplayState(s);
    }
    s->english = !s->english;
    s->modifierCandidate = Key();
    if (!s->selectionPending) {
      ic->inputPanel().reset();
      panel(ic, s);
    }
    modeChanged(ic, s);
  }

public:
  explicit WeType(Instance *instance)
      : instance_(instance), factory_([this](InputContext &ic) {
          return new State(++nextId_, ic);
        }) {
    reloadSettings();
    instance_->inputContextManager().registerProperty("wetypexState",
                                                      &factory_);
    xkbStateConnection_ = instance_->connect<Instance::XkbStateMaskChanged>(
        [this](const std::string &display, const auto &, const auto &mask) {
          auto *ic = instance_->lastFocusedInputContext();
          if (!ic || !ic->hasFocus() || ic->display() != display ||
              ic->capabilityFlags().test(CapabilityFlag::Password))
            return;
          const auto *entry = instance_->inputMethodEntry(ic);
          if (!entry || entry->uniqueName() != "wetypex")
            return;
          auto *s = state(ic);
          if (!s->active)
            return;
          s->capsLockFromDisplay = mask.has_value();
          setCapsLock(ic, s, lockedCaps(mask));
        });
    languageModifierWatcher_ = instance_->watchEvent(
        EventType::InputContextKeyEvent, EventWatcherPhase::PreInputMethod,
        [this](Event &event) {
          auto &key = static_cast<KeyEvent &>(event);
          if (key.filtered())
            return;
          auto *ic = key.inputContext();
          auto *entry = instance_->inputMethodEntry(ic);
          if (!entry || entry->uniqueName() != "wetypex" ||
              !state(ic)->active ||
              ic->capabilityFlags().test(CapabilityFlag::Password))
            return;
          auto *s = state(ic);
          const auto sym = key.key().sym();
          const bool explicitGlobalModifier = std::any_of(
              instance_->globalConfig().altTriggerKeys().begin(),
              instance_->globalConfig().altTriggerKeys().end(),
              [&](const Key &candidate) {
                return candidate.isModifier() && !bareModifier(candidate) &&
                       (key.key().check(candidate) ||
                        key.key().isReleaseOfModifier(candidate));
              });
          const bool languageModifier =
              !explicitGlobalModifier &&
              (((sym == FcitxKey_Shift_L || sym == FcitxKey_Shift_R) &&
                *config_.shortcuts->shiftSwitch) ||
               ((sym == FcitxKey_Control_L || sym == FcitxKey_Control_R) &&
                *config_.shortcuts->ctrlSwitch));
          const bool pendingSwitch =
              key.isRelease() && s->modifierCandidate.isModifier() &&
              languageSwitchKey(s->modifierCandidate) &&
              key.key().isReleaseOfModifier(s->modifierCandidate);
          const bool compositionShortcut =
              !s->english && !s->preedit.empty() && !key.key().isModifier() &&
              compositionShortcutKey(key.key());
          if (!languageModifier && !languageSwitchKey(key.key()) &&
              !pendingSwitch && !compositionShortcut)
            return;
          if (key.key().isModifier() && !replayingKeys_) {
            auto modifier = key;
            keyEvent(*entry, modifier);
            key.filter();
          } else {
            keyEvent(*entry, key);
            key.filterAndAccept();
          }
        });
    timer_ = instance_->eventLoop().addTimeEvent(
        CLOCK_MONOTONIC, now(CLOCK_MONOTONIC) + 100000, 0,
        [this](auto *source, uint64_t time) {
          reapHelpers();
          bool pending = false;
          uint64_t panelWake = 0;
          for (auto &[id, ref] : contexts_)
            if (auto *ic = ref.get()) {
              auto *s = ic->propertyFor(&factory_);
              if (s->initialPanelDeadline) {
                if (!s->active || !ic->hasFocus() ||
                    ic->capabilityFlags().test(CapabilityFlag::Password)) {
                  s->initialPanelDeadline = 0;
                } else if (time >= s->initialPanelDeadline)
                  panel(ic, s);
                if (s->initialPanelDeadline &&
                    (!panelWake || s->initialPanelDeadline < panelWake))
                  panelWake = s->initialPanelDeadline;
              }
              pending |= s->active && s->seq > s->applied;
              if (networkEnabled_ && *config_.input->cloudCandidates &&
                  !backendUpdates_ && ready_ && s->active && ic->hasFocus() &&
                  !s->preedit.empty() && s->seq == s->applied &&
                  time < s->cloudPollUntil &&
                  time >= s->lastCloudPoll + 100000) {
                s->lastCloudPoll = time;
                send(ic, "poll");
              }
            }
          if (child_ > 0 && (!ready_ || pending) &&
              time >= activity_ + (ready_ ? 30000000 : 180000000))
            fail();
          if (child_ <= 0 && restartAt_ && time >= restartAt_) {
            restartAt_ = 0;
            if (!start())
              scheduleRestart();
          }
          const auto next = time + 100000;
          source->setAccuracy(panelWake ? 1000 : 0);
          source->setTime(panelWake ? std::min(next, panelWake) : next);
          source->setEnabled(true);
          return true;
        });
    if (!start()) {
      failed_ = true;
      scheduleRestart();
    }
  }

  ~WeType() override {
    xkbStateConnection_.disconnect();
    languageModifierWatcher_.reset();
    timer_.reset();
    stop();
    stopSync();
    reapHelpers();
  }

  const Configuration *getConfig() const override { return &config_; }
  const Configuration *
  getConfigForInputMethod(const InputMethodEntry &) const override {
    return &config_;
  }

  std::string subMode(const InputMethodEntry &, InputContext &ic) override {
    return modeDescription(state(&ic));
  }

  std::string subModeIconImpl(const InputMethodEntry &, InputContext &ic) override {
    const auto *s = state(&ic);
    return s->english ? (s->capsLock ? "fcitx5-wetypex-en-caps"
                                     : "fcitx5-wetypex-en")
                      : s->traditional ? "fcitx5-wetypex-traditional"
                                       : "fcitx5-wetypex-zh";
  }

  std::string subModeLabelImpl(const InputMethodEntry &, InputContext &ic) override {
    const auto *s = state(&ic);
    return s->english ? (s->capsLock ? "A" : "a")
                      : s->traditional ? "繁" : "中";
  }

  void setConfig(const RawConfig &raw) override {
    const auto before = config_;
    config_.load(raw, true);
    saveNativeConfig();
    if (frontendOnly(before)) {
      refreshPresentation();
      return;
    }
    if (networkEnabled_) {
      applyDeviceFunctions();
      startSync();
    } else {
      stopSync();
    }
    stop();
    invalidateSessions();
    if (!start()) {
      failed_ = true;
      scheduleRestart();
    }
  }

  void setConfigForInputMethod(const InputMethodEntry &,
                               const RawConfig &raw) override {
    setConfig(raw);
  }

  void reloadConfig() override {
    const auto before = config_;
    auto oldEngineSettings = std::move(engineSettings_);
    reloadSettings();
    if (frontendOnly(before) && oldEngineSettings && engineSettings_ &&
        json_object_equal(oldEngineSettings.get(), engineSettings_.get())) {
      refreshPresentation();
      return;
    }
    if (networkEnabled_)
      startSync();
    else
      stopSync();
    stop();
    invalidateSessions();
    if (!start()) {
      failed_ = true;
      scheduleRestart();
    }
  }

  void activate(const InputMethodEntry &, InputContextEvent &e) override {
    reloadSettings();
    if (networkEnabled_)
      startSync();
    else
      stopSync();
    auto *ic = e.inputContext();
    auto *current = state(ic);
    current->capsLock = current->capsLockFromDisplay = false;
    if (const auto mask = instance_->xkbStateMask(ic->display())) {
      current->capsLockFromDisplay = true;
      current->capsLock = lockedCaps(mask);
    }
    current->active = true;
    if (!current->languageInitialized ||
        e.type() == EventType::InputContextSwitchInputMethod) {
      current->english = *config_.input->defaultLanguage ==
                         wetype_config::DefaultLanguage::English;
      current->languageInitialized = true;
    }
    if (ic->capabilityFlags().test(CapabilityFlag::Password))
      return;
    panel(ic, current);
    send(ic, "open");
    modeChanged(ic, current, false);
  }

  void reset(const InputMethodEntry &, InputContextEvent &e) override {
    auto *ic = e.inputContext();
    auto *s = state(ic);
    s->pressedShifts = 0;
    s->modifierCandidate = Key();
    s->selectionPending = false;
    s->deferredKeys.clear();
    ++s->epoch;
    s->initialPanelDeadline = 0;
    s->preedit.clear();
    s->cursor = 0;
    clearDisplayState(s);
    s->cloudPollUntil = 0;
    ic->inputPanel().reset();
    if (child_ > 0)
      send(ic, "reset");
    ic->updatePreedit();
    ic->updateUserInterface(UserInterfaceComponent::InputPanel);
  }

  void deactivate(const InputMethodEntry &entry,
                  InputContextEvent &e) override {
    auto *s = state(e.inputContext());
    s->active = false;
    reset(entry, e);
    if (child_ > 0)
      send(e.inputContext(), "close");
  }

  void select(InputContext *ic, unsigned index, int64_t revision = -1) {
    auto *s = state(ic);
    if (s->selectionPending || !s->active || !ic->hasFocus() ||
        ic->capabilityFlags().test(CapabilityFlag::Password))
      return;
    if (revision >= 0) {
      auto *list = dynamic_cast<CommonCandidateList *>(
          ic->inputPanel().candidateList().get());
      if (!list || index >= unsigned(list->totalSize()))
        return;
    }
    if (revision < 0 && s->preedit.empty())
      return;
    if (!send(ic, "select", "", int(index), revision))
      return;
    s->selectionPending = true;
  }

  bool selectByKey(InputContext *ic, int pageIndex = -1) {
    auto *s = state(ic);
    if (pageIndex >= pageSize_)
      return false;
    if (s->selectionPending)
      return true;
    if (s->inputSeq > s->applied) {
      const unsigned index =
          pageIndex < 0 ? unsigned(s->candidateCursor)
                        : unsigned(s->candidatePage * pageSize_ + pageIndex);
      select(ic, index);
      return true;
    }
    auto candidates = ic->inputPanel().candidateList();
    auto *list = dynamic_cast<CommonCandidateList *>(candidates.get());
    const int index = pageIndex < 0 && list ? std::max(list->cursorIndex(), 0)
                                            : std::max(pageIndex, 0);
    if (list && index >= 0 && index < list->size()) {
      list->candidate(index).select(ic);
      return true;
    }
    if (pageIndex < 0 && !s->preedit.empty()) {
      if (send(ic, "raw"))
        s->selectionPending = true;
      return true;
    }
    return false;
  }

  void keyEvent(const InputMethodEntry &, KeyEvent &e) override {
    auto key = e.key();
    auto *ic = e.inputContext();
    auto *s = state(ic);
    auto sym = key.sym();
    if (sym >= FcitxKey_KP_0 && sym <= FcitxKey_KP_9)
      sym = KeySym(FcitxKey_0 + (sym - FcitxKey_KP_0));
    switch (sym) {
    case FcitxKey_KP_Space: sym = FcitxKey_space; break;
    case FcitxKey_KP_Tab: sym = FcitxKey_Tab; break;
    case FcitxKey_KP_Home: sym = FcitxKey_Home; break;
    case FcitxKey_KP_End: sym = FcitxKey_End; break;
    case FcitxKey_KP_Left: sym = FcitxKey_Left; break;
    case FcitxKey_KP_Right: sym = FcitxKey_Right; break;
    case FcitxKey_KP_Up: sym = FcitxKey_Up; break;
    case FcitxKey_KP_Down: sym = FcitxKey_Down; break;
    case FcitxKey_KP_Prior: sym = FcitxKey_Page_Up; break;
    case FcitxKey_KP_Next: sym = FcitxKey_Page_Down; break;
    case FcitxKey_KP_Delete: sym = FcitxKey_Delete; break;
    default: break;
    }
    bool keypadOperator = true;
    switch (sym) {
    case FcitxKey_KP_Add: sym = FcitxKey_plus; break;
    case FcitxKey_KP_Subtract: sym = FcitxKey_minus; break;
    case FcitxKey_KP_Multiply: sym = FcitxKey_asterisk; break;
    case FcitxKey_KP_Divide: sym = FcitxKey_slash; break;
    case FcitxKey_KP_Decimal: sym = FcitxKey_period; break;
    case FcitxKey_KP_Separator: sym = FcitxKey_comma; break;
    case FcitxKey_KP_Equal: sym = FcitxKey_equal; break;
    default: keypadOperator = false; break;
    }
    if (!s->active || ic->capabilityFlags().test(CapabilityFlag::Password))
      return;
    if (!s->capsLockFromDisplay && !replayingKeys_ && !e.isRelease() &&
        e.origKey().code() && e.origKey().sym() != FcitxKey_Caps_Lock)
      setCapsLock(ic, s, e.origKey().states().test(KeyState::CapsLock));
    if (!replayingKeys_) {
      const uint8_t shift = sym == FcitxKey_Shift_L ? 1 :
                            sym == FcitxKey_Shift_R ? 2 : 0;
      if (shift) {
        if (e.isRelease())
          s->pressedShifts &= ~shift;
        else
          s->pressedShifts |= shift;
      }
    }
    if (s->selectionPending && (sym != FcitxKey_Escape || replayingKeys_)) {
      s->deferredKeys.push_back({e.rawKey(), e.isRelease(), e.time()});
      e.filterAndAccept();
      return;
    }
    if (e.isRelease()) {
      const auto pressed = s->modifierCandidate;
      const bool releasedModifier =
          pressed.isModifier() && key.isReleaseOfModifier(pressed);
      if ((sym == FcitxKey_Shift_L || sym == FcitxKey_Shift_R) &&
          s->pressedShifts) {
        s->modifierCandidate = Key();
        return;
      }
      if (releasedModifier && languageSwitchKey(pressed)) {
        switchLanguage(ic, s);
        e.filterAndAccept();
      }
      if (releasedModifier)
        s->modifierCandidate = Key();
      return;
    }
    if (key.isModifier()) {
      s->modifierCandidate = languageSwitchKey(key) ? key : Key();
      return;
    }
    s->modifierCandidate = Key();
    if (languageSwitchKey(key)) {
      if (!e.rawKey().states().test(KeyState::Repeat))
        switchLanguage(ic, s);
      e.filterAndAccept();
      return;
    }
    if (*config_.shortcuts->traditionalSwitch &&
        key.checkKeyList(*config_.shortcuts->traditionalSwitchKeys)) {
      if (!e.rawKey().states().test(KeyState::Repeat)) {
        s->traditional = !s->traditional;
        if (child_ > 0)
          send(ic, "reconfigure");
        modeChanged(ic, s);
      }
      e.filterAndAccept();
      return;
    }
    if (*config_.shortcuts->halfFull &&
        key.checkKeyList(*config_.shortcuts->halfFullKeys)) {
      if (!e.rawKey().states().test(KeyState::Repeat)) {
        s->fullWidth = !s->fullWidth;
        modeChanged(ic, s);
      }
      e.filterAndAccept();
      return;
    }
    const bool commandModifiers =
        key.states().toInteger() & uint32_t(KeyState::SimpleMask) &
        ~uint32_t(KeyState::Shift);
    const bool composing = !s->preedit.empty();
    if (commandModifiers && !(composing && compositionShortcutKey(key)))
      return;

    if (s->english) {
      if (s->fullWidth && sym >= 0x20 && sym <= 0x7e) {
        const char ascii = char(sym);
        if (punctuationEntry(ascii))
          commitSymbol(ic, s, ascii, true);
        else
          ic->commitString(
              utf8::UCS4ToUTF8(sym == FcitxKey_space ? 0x3000 : sym + 0xfee0));
        e.filterAndAccept();
      }
      return;
    }

    if (failed_) {
      if (composing && sym == FcitxKey_Return) {
        ic->commitString(s->preedit);
        s->preedit.clear();
        s->cursor = 0;
        clearDisplayState(s);
        ic->inputPanel().reset();
        panel(ic, s);
        e.filterAndAccept();
      }
      return;
    }

    auto typeCharacter = [&](char character) {
      std::string text(1, character);
      s->cursor = std::min(s->cursor, s->preedit.size());
      s->preedit.insert(s->cursor, text);
      ++s->cursor;
      clearDisplayState(s);
      if (networkEnabled_ && *config_.input->cloudCandidates &&
          !backendUpdates_ && character != '\'')
        s->cloudPollUntil = now(CLOCK_MONOTONIC) + 8000000;
      send(ic, "key", text);
      panel(ic, s);
      e.filterAndAccept();
    };

    const bool editableSpelling = composing && !s->editableBegin && !s->fullWidth;
    const bool address = editableSpelling &&
        (ic->capabilityFlags().test(CapabilityFlag::Email) ||
         ic->capabilityFlags().test(CapabilityFlag::Url) ||
         s->preedit.find_first_of("@._+-") != std::string::npos);

    const bool pageDown =
        sym == FcitxKey_Page_Down ||
        key.checkKeyList(instance_->globalConfig().defaultNextPage()) ||
        (!keypadOperator && sym == FcitxKey_equal) ||
        sym == FcitxKey_bracketright;
    const bool pageUp =
        sym == FcitxKey_Page_Up ||
        key.checkKeyList(instance_->globalConfig().defaultPrevPage()) ||
        (!keypadOperator && !address && sym == FcitxKey_minus) ||
        sym == FcitxKey_bracketleft;
    const bool previousCandidate =
        key.checkKeyList(instance_->globalConfig().defaultPrevCandidate()) ||
        sym == FcitxKey_Up;
    const bool nextCandidate =
        key.checkKeyList(instance_->globalConfig().defaultNextCandidate()) ||
        sym == FcitxKey_Down;

    auto *list = dynamic_cast<CommonCandidateList *>(
        ic->inputPanel().candidateList().get());

    const Key navigationKey(sym, key.states());
    const bool horizontalNavigation =
        navigationKey.check(FcitxKey_Left) || navigationKey.check(FcitxKey_Right);
    if (composing && horizontalNavigation && deferUntilCandidates(s, e))
      return;
    const bool candidateNavigation =
        composing && horizontalNavigation && list && list->size() &&
        ((sym == FcitxKey_Left && list->globalCursorIndex() > 0) ||
         (sym == FcitxKey_Right && s->cursor >= s->preedit.size()));
    if (candidateNavigation) {
      moveHorizontalCandidate(*list, sym == FcitxKey_Right);
      s->candidatePage = list->currentPage();
      s->candidateCursor = list->globalCursorIndex();
      ic->updateUserInterface(UserInterfaceComponent::InputPanel);
      e.filterAndAccept();
      return;
    }
    if (composing && (sym == FcitxKey_Left || sym == FcitxKey_Right ||
                      sym == FcitxKey_Home || sym == FcitxKey_End)) {
      size_t target = s->cursor;
      if (sym == FcitxKey_Home) {
        target = s->editableBegin;
      } else if (sym == FcitxKey_End) {
        target = s->preedit.size();
      } else if (sym == FcitxKey_Left && target) {
        size_t previous = s->editableBegin;
        for (const auto stop : s->cursorStops) {
          if (stop >= target)
            break;
          if (stop >= s->editableBegin)
            previous = stop;
        }
        if (s->cursorStops.empty() && target > s->editableBegin) {
          previous = target - 1;
          while (previous > s->editableBegin &&
                 (static_cast<unsigned char>(s->preedit[previous]) & 0xc0) == 0x80)
            --previous;
        }
        target = previous;
      } else if (sym == FcitxKey_Right && target < s->preedit.size()) {
        const auto next = std::upper_bound(s->cursorStops.begin(),
                                           s->cursorStops.end(), target);
        target = next != s->cursorStops.end()
                     ? *next
                     : target + firstUtf8Size(std::string_view(s->preedit).substr(target));
      }
      target = std::min(target, s->preedit.size());
      if (target != s->cursor) {
        s->cursor = target;
        clearDisplayState(s);
        send(ic, "move", "", 0, -1, int64_t(target));
        panel(ic, s);
      }
      e.filterAndAccept();
      return;
    }
    if (composing && (pageDown || pageUp)) {
      if (list) {
        if (pageDown) {
          if (list->hasNext())
            list->next();
        } else if (list->hasPrev())
          list->prev();
        s->candidatePage = list->currentPage();
        s->candidateCursor = list->globalCursorIndex();
        ic->updateUserInterface(UserInterfaceComponent::InputPanel);
      }
      e.filterAndAccept();
      return;
    }
    if (composing && list && (previousCandidate || nextCandidate)) {
      if (previousCandidate)
        list->prevCandidate();
      else
        list->nextCandidate();
      s->candidatePage = list->currentPage();
      s->candidateCursor = list->globalCursorIndex();
      ic->updateUserInterface(UserInterfaceComponent::InputPanel);
      e.filterAndAccept();
      return;
    }

    const bool addressSeparator = sym == FcitxKey_period ||
        sym == FcitxKey_underscore || sym == FcitxKey_plus ||
        sym == FcitxKey_minus;
    if (editableSpelling && !commandModifiers && !keypadOperator &&
        (addressSeparator || sym == FcitxKey_at ||
         (address && sym >= FcitxKey_0 && sym <= FcitxKey_9))) {
      const bool literal = address || sym == FcitxKey_at;
      if (!literal && deferUntilCandidates(s, e))
        return;
      if (literal || firstCandidateMatchesSpelling(s)) {
        typeCharacter(char(sym));
        return;
      }
    }
    if (composing &&
        (sym == FcitxKey_space || (sym >= FcitxKey_1 && sym <= FcitxKey_9))) {
      if (selectByKey(ic, sym == FcitxKey_space ? -1 : int(sym - FcitxKey_1)))
        e.filterAndAccept();
      return;
    }
    if (commandModifiers)
      return;
    if (composing && s->editableBegin &&
        (sym == FcitxKey_BackSpace || sym == FcitxKey_Delete)) {
      const bool backward = sym == FcitxKey_BackSpace;
      if ((backward || s->cursor < s->preedit.size()) &&
          send(ic, backward ? "backspace" : "delete"))
        s->selectionPending = true;
      e.filterAndAccept();
      return;
    }
    if (composing && sym == FcitxKey_BackSpace) {
      s->cursor = std::min(s->cursor, s->preedit.size());
      if (s->cursor) {
        size_t pos = s->cursor - 1;
        while (pos &&
               (static_cast<unsigned char>(s->preedit[pos]) & 0xc0) == 0x80)
          --pos;
        s->preedit.erase(pos, s->cursor - pos);
        s->cursor = pos;
        clearDisplayState(s);
      }
      send(ic, "backspace");
      panel(ic, s);
      e.filterAndAccept();
      return;
    }
    if (composing && sym == FcitxKey_Delete) {
      s->cursor = std::min(s->cursor, s->preedit.size());
      if (s->cursor < s->preedit.size()) {
        const auto count =
            firstUtf8Size(std::string_view(s->preedit).substr(s->cursor));
        s->preedit.erase(s->cursor, count);
        clearDisplayState(s);
        send(ic, "delete");
        panel(ic, s);
      }
      e.filterAndAccept();
      return;
    }
    if (composing && (sym == FcitxKey_Escape || sym == FcitxKey_Return ||
                      sym == FcitxKey_KP_Enter)) {
      const bool reset = sym == FcitxKey_Escape;
      const bool sent = send(ic, reset ? "reset" : "raw");
      if (reset || !sent) {
        s->preedit.clear();
        s->cursor = 0;
        clearDisplayState(s);
        ic->inputPanel().setCandidateList(nullptr);
        panel(ic, s);
      }
      e.filterAndAccept();
      return;
    }

    const bool lower = sym >= FcitxKey_a && sym <= FcitxKey_z;
    const bool upper = sym >= FcitxKey_A && sym <= FcitxKey_Z;
    const bool digit = sym >= FcitxKey_0 && sym <= FcitxKey_9;
    const bool ascii = sym >= 0x20 && sym <= 0x7e;
    const char asciiChar = ascii ? char(sym) : 0;
    const auto *entry = ascii ? punctuationEntry(asciiChar) : nullptr;

    if (keypadOperator) {
      const auto literal = s->fullWidth
                               ? utf8::UCS4ToUTF8(uint32_t(sym) + 0xfee0)
                               : std::string(1, asciiChar);
      if (composing)
        send(ic, "punctuation", std::string(1, asciiChar), 0, -1, -1, literal);
      else
        ic->commitString(literal);
      e.filterAndAccept();
      return;
    }

    const bool separator = composing && sym == FcitxKey_apostrophe;
    if (!composing && s->fullWidth &&
        (upper || digit || sym == FcitxKey_space)) {
      ic->commitString(
          utf8::UCS4ToUTF8(sym == FcitxKey_space ? 0x3000 : sym + 0xfee0));
      e.filterAndAccept();
      return;
    }
    if (!composing && entry) {
      if (commitSymbol(ic, s, asciiChar, false))
        e.filterAndAccept();
      return;
    }
    if (composing && entry && !separator) {
      std::string mapped = mappedSymbol(s, asciiChar, false);
      auto [left, right] = splitPair(mapped);
      if (entry->pairType == 2 && chinesePunctuation_ && !right.empty()) {
        bool &leftNext = asciiChar == '"' ? s->doubleQuoteLeft : s->singleQuoteLeft;
        mapped = leftNext ? left : right;
        leftNext = !leftNext;
      } else if (entry->pairType && !right.empty()) {
        mapped = left;
      }
      send(ic, "punctuation", std::string(1, asciiChar), 0, -1, -1, mapped);
      e.filterAndAccept();
      return;
    }
    if (lower || upper || separator) {
      typeCharacter(asciiChar);
    }
  }
};

void Word::select(InputContext *ic) const {
  engine_->select(ic, index_, revision_);
}

class Factory : public AddonFactory {
  AddonInstance *create(AddonManager *m) override {
    return new WeType(m->instance());
  }
};

} // namespace

FCITX_ADDON_FACTORY(Factory)
