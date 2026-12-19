#include "text_helpers.hpp"
#include "wetype.hpp"
#include <algorithm>
#include <fcitx-utils/capabilityflags.h>
#include <fcitx-utils/misc.h>
#include <fcitx-utils/utf8.h>
#include <fcitx/addonfactory.h>
#include <fcitx/addonmanager.h>
#include <fcitx/globalconfig.h>
#include <fcitx/inputcontextmanager.h>
#include <fcitx/inputmethodentry.h>
#include <fcitx/inputpanel.h>
#include <fcitx/statusarea.h>
#include <strings.h>
#include <utility>

namespace wetypex {
using namespace fcitx;

WeType::WeType(Instance *instance)
    : instance_(instance),
      factory_([this](InputContext &ic) { return new State(++nextId_, ic); }) {
  reloadSettings();
  instance_->inputContextManager().registerProperty("wetypexState", &factory_);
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
        if (!entry || entry->uniqueName() != "wetypex" || !state(ic)->active ||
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
        return handleTimerTick(source, time);
      });
  if (!start()) {
    failed_ = true;
    scheduleRestart();
  }
}

WeType::~WeType() {
  xkbStateConnection_.disconnect();
  languageModifierWatcher_.reset();
  timer_.reset();
  stop();
  stopSync();
  reapHelpers();
}

State *WeType::state(InputContext *ic) {
  auto *s = ic->propertyFor(&factory_);
  contexts_[s->id] = ic->watch();
  return s;
}

void WeType::setCapsLock(InputContext *ic, State *s, bool locked) {
  if (std::exchange(s->capsLock, locked) != locked && s->english)
    ic->updateUserInterface(UserInterfaceComponent::StatusArea);
}

std::string WeType::mappedSymbol(State *s, char ascii, bool asciiMode) const {
  const auto *entry = punctuationEntry(ascii);
  if (!entry)
    return std::string(1, ascii);
  if (s->fullWidth)
    return asciiMode || !chinesePunctuation_ ? entry->englishFull : entry->full;
  return asciiMode || !chinesePunctuation_ ? entry->englishHalf : entry->normal;
}

bool WeType::commitSymbol(InputContext *ic, State *s, char ascii,
                          bool asciiMode) {
  const auto *entry = punctuationEntry(ascii);
  if (!entry)
    return false;
  std::string mapped = mappedSymbol(s, ascii, asciiMode);
  auto [left, right] = splitPair(mapped);
  if (entry->pairType == 2 && !asciiMode && chinesePunctuation_ &&
      !right.empty()) {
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

bool WeType::deferUntilCandidates(State *s, KeyEvent &event) {
  if (s->inputSeq <= s->applied)
    return false;
  s->deferredKeys.push_back({event.rawKey(), event.isRelease(), event.time()});
  s->selectionPending = true;
  event.filterAndAccept();
  return true;
}

bool WeType::firstCandidateMatchesSpelling(const State *s) {
  if (s->candidateCursor || !candidateArraySize(s->candidates.get()))
    return false;
  auto *word = json_object_array_get_idx(s->candidates.get(), 0);
  return json_object_is_type(word, json_type_string) &&
         size_t(json_object_get_string_len(word)) == s->preedit.size() &&
         !strcasecmp(json_object_get_string(word), s->preedit.c_str());
}

bool WeType::languageSwitchKey(const Key &key) const {
  if (bareModifier(key)) {
    if (key.sym() == FcitxKey_Shift_L || key.sym() == FcitxKey_Shift_R)
      return *config_.shortcuts->shiftSwitch;
    if (key.sym() == FcitxKey_Control_L || key.sym() == FcitxKey_Control_R)
      return *config_.shortcuts->ctrlSwitch;
  }
  return key.checkKeyList(*config_.shortcuts->languageSwitchKeys);
}

bool WeType::compositionShortcutKey(const Key &key) const {
  return key.checkKeyList(instance_->globalConfig().defaultPrevPage()) ||
         key.checkKeyList(instance_->globalConfig().defaultNextPage()) ||
         key.checkKeyList(instance_->globalConfig().defaultPrevCandidate()) ||
         key.checkKeyList(instance_->globalConfig().defaultNextCandidate());
}

void WeType::switchLanguage(InputContext *ic, State *s) {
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

void WeType::activate(const InputMethodEntry &, InputContextEvent &e) {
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

void WeType::reset(const InputMethodEntry &, InputContextEvent &e) {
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

void WeType::deactivate(const InputMethodEntry &entry, InputContextEvent &e) {
  auto *s = state(e.inputContext());
  s->active = false;
  reset(entry, e);
  if (child_ > 0)
    send(e.inputContext(), "close");
}

void WeType::select(InputContext *ic, unsigned index, int64_t revision) {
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

bool WeType::selectByKey(InputContext *ic, int pageIndex) {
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

void WeType::typeCharacter(InputContext *ic, State *s, char character,
                           KeyEvent &e) {
  std::string text(1, character);
  s->cursor = std::min(s->cursor, s->preedit.size());
  s->preedit.insert(s->cursor, text);
  ++s->cursor;
  clearDisplayState(s);
  if (networkEnabled_ && *config_.input->cloudCandidates && !backendUpdates_ &&
      character != '\'')
    s->cloudPollUntil = now(CLOCK_MONOTONIC) + 8000000;
  send(ic, "key", text);
  panel(ic, s);
  e.filterAndAccept();
}

bool WeType::handleModifierAndShortcuts(InputContext *ic, State *s,
                                        const Key &key, KeySym sym,
                                        KeyEvent &e) {
  if (!s->capsLockFromDisplay && !replayingKeys_ && !e.isRelease() &&
      e.origKey().code() && e.origKey().sym() != FcitxKey_Caps_Lock)
    setCapsLock(ic, s, e.origKey().states().test(KeyState::CapsLock));
  if (!replayingKeys_) {
    const uint8_t shift =
        sym == FcitxKey_Shift_L ? 1 : sym == FcitxKey_Shift_R ? 2 : 0;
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
    return true;
  }
  if (e.isRelease()) {
    const auto pressed = s->modifierCandidate;
    const bool releasedModifier =
        pressed.isModifier() && key.isReleaseOfModifier(pressed);
    if ((sym == FcitxKey_Shift_L || sym == FcitxKey_Shift_R) &&
        s->pressedShifts) {
      s->modifierCandidate = Key();
      return true;
    }
    if (releasedModifier && languageSwitchKey(pressed)) {
      switchLanguage(ic, s);
      e.filterAndAccept();
    }
    if (releasedModifier)
      s->modifierCandidate = Key();
    return true;
  }
  if (key.isModifier()) {
    s->modifierCandidate = languageSwitchKey(key) ? key : Key();
    return true;
  }
  s->modifierCandidate = Key();
  if (languageSwitchKey(key)) {
    if (!e.rawKey().states().test(KeyState::Repeat))
      switchLanguage(ic, s);
    e.filterAndAccept();
    return true;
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
    return true;
  }
  if (*config_.shortcuts->halfFull &&
      key.checkKeyList(*config_.shortcuts->halfFullKeys)) {
    if (!e.rawKey().states().test(KeyState::Repeat)) {
      s->fullWidth = !s->fullWidth;
      modeChanged(ic, s);
    }
    e.filterAndAccept();
    return true;
  }
  return false;
}

bool WeType::handleNavigationKey(InputContext *ic, State *s, const Key &key,
                                 KeySym sym, bool keypadOperator, bool address,
                                 KeyEvent &e) {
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
  if (horizontalNavigation && deferUntilCandidates(s, e))
    return true;

  const bool candidateNavigation =
      horizontalNavigation && list && list->size() &&
      ((sym == FcitxKey_Left && list->globalCursorIndex() > 0) ||
       (sym == FcitxKey_Right && s->cursor >= s->preedit.size()));
  if (candidateNavigation) {
    moveHorizontalCandidate(*list, sym == FcitxKey_Right);
    s->candidatePage = list->currentPage();
    s->candidateCursor = list->globalCursorIndex();
    ic->updateUserInterface(UserInterfaceComponent::InputPanel);
    e.filterAndAccept();
    return true;
  }
  if (sym == FcitxKey_Left || sym == FcitxKey_Right || sym == FcitxKey_Home ||
      sym == FcitxKey_End) {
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
               (static_cast<unsigned char>(s->preedit[previous]) & 0xc0) ==
                   0x80)
          --previous;
      }
      target = previous;
    } else if (sym == FcitxKey_Right && target < s->preedit.size()) {
      const auto next = std::upper_bound(s->cursorStops.begin(),
                                         s->cursorStops.end(), target);
      target = next != s->cursorStops.end()
                   ? *next
                   : target + firstUtf8Size(
                                  std::string_view(s->preedit).substr(target));
    }
    target = std::min(target, s->preedit.size());
    if (target != s->cursor) {
      s->cursor = target;
      clearDisplayState(s);
      send(ic, "move", "", 0, -1, int64_t(target));
      panel(ic, s);
    }
    e.filterAndAccept();
    return true;
  }
  if (pageDown || pageUp) {
    if (list) {
      if (pageDown) {
        if (list->hasNext())
          list->next();
      } else if (list->hasPrev()) {
        list->prev();
      }
      s->candidatePage = list->currentPage();
      s->candidateCursor = list->globalCursorIndex();
      ic->updateUserInterface(UserInterfaceComponent::InputPanel);
    }
    e.filterAndAccept();
    return true;
  }
  if (list && (previousCandidate || nextCandidate)) {
    if (previousCandidate)
      list->prevCandidate();
    else
      list->nextCandidate();
    s->candidatePage = list->currentPage();
    s->candidateCursor = list->globalCursorIndex();
    ic->updateUserInterface(UserInterfaceComponent::InputPanel);
    e.filterAndAccept();
    return true;
  }
  return false;
}

bool WeType::handleEditingKey(InputContext *ic, State *s, KeySym sym,
                              KeyEvent &e) {
  if (s->editableBegin &&
      (sym == FcitxKey_BackSpace || sym == FcitxKey_Delete)) {
    const bool backward = sym == FcitxKey_BackSpace;
    if ((backward || s->cursor < s->preedit.size()) &&
        send(ic, backward ? "backspace" : "delete"))
      s->selectionPending = true;
    e.filterAndAccept();
    return true;
  }
  if (sym == FcitxKey_BackSpace) {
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
    return true;
  }
  if (sym == FcitxKey_Delete) {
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
    return true;
  }
  if (sym == FcitxKey_Escape || sym == FcitxKey_Return ||
      sym == FcitxKey_KP_Enter) {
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
    return true;
  }
  return false;
}

void WeType::handleCharacterAndPunctuation(InputContext *ic, State *s,
                                           KeySym sym, bool keypadOperator,
                                           KeyEvent &e) {
  const bool composing = !s->preedit.empty();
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
  if (lower || upper || separator)
    typeCharacter(ic, s, asciiChar, e);
}

void WeType::keyEvent(const InputMethodEntry &, KeyEvent &e) {
  auto key = e.key();
  auto *ic = e.inputContext();
  auto *s = state(ic);
  auto sym = key.sym();
  const bool keypadOperator = normalizeKeypadSym(sym);

  if (!s->active || ic->capabilityFlags().test(CapabilityFlag::Password))
    return;
  if (handleModifierAndShortcuts(ic, s, key, sym, e))
    return;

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

  const bool editableSpelling = composing && !s->editableBegin && !s->fullWidth;
  const bool address =
      editableSpelling &&
      (ic->capabilityFlags().test(CapabilityFlag::Email) ||
       ic->capabilityFlags().test(CapabilityFlag::Url) ||
       s->preedit.find_first_of("@._+-") != std::string::npos);

  if (composing && handleNavigationKey(ic, s, key, sym, keypadOperator, address, e))
    return;

  const bool addressSeparator =
      sym == FcitxKey_period || sym == FcitxKey_underscore ||
      sym == FcitxKey_plus || sym == FcitxKey_minus;
  if (editableSpelling && !commandModifiers && !keypadOperator &&
      (addressSeparator || sym == FcitxKey_at ||
       (address && sym >= FcitxKey_0 && sym <= FcitxKey_9))) {
    const bool literal = address || sym == FcitxKey_at;
    if (!literal && deferUntilCandidates(s, e))
      return;
    if (literal || firstCandidateMatchesSpelling(s)) {
      typeCharacter(ic, s, char(sym), e);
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
  if (composing && handleEditingKey(ic, s, sym, e))
    return;
  handleCharacterAndPunctuation(ic, s, sym, keypadOperator, e);
}

class Factory : public AddonFactory {
  AddonInstance *create(AddonManager *m) override {
    return new WeType(m->instance());
  }
};

} // namespace wetypex

FCITX_ADDON_FACTORY(wetypex::Factory)
