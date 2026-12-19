#include "text_helpers.hpp"
#include "wetype.hpp"
#include <algorithm>
#include <fcitx-utils/capabilityflags.h>
#include <fcitx-utils/misc.h>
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
            passwordBlocked(ic))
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
            passwordBlocked(ic))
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
}

State *WeType::state(InputContext *ic) {
  auto *s = ic->propertyFor(&factory_);
  contexts_[s->id] = ic->watch();
  return s;
}

bool WeType::passwordBlocked(InputContext *ic) const {
  return *config_.input->passwordProtection &&
         ic->capabilityFlags().test(CapabilityFlag::Password);
}

void WeType::setCapsLock(InputContext *ic, State *s, bool locked) {
  if (std::exchange(s->capsLock, locked) != locked && s->english)
    ic->updateUserInterface(UserInterfaceComponent::StatusArea);
}

std::string WeType::resolveSymbol(State *s, char ascii, bool asciiMode) const {
  const auto *entry = punctuationEntry(ascii);
  if (!entry)
    return std::string(1, ascii);
  const bool englishPunct = asciiMode || !chinesePunctuation_;
  const char *mapped = s->fullWidth
                           ? (englishPunct ? entry->englishFull : entry->full)
                           : (englishPunct ? entry->englishHalf : entry->normal);
  if (entry->alternatingQuote && !englishPunct) {
    const std::string_view pair(mapped);
    const size_t first = std::min(firstUtf8Size(pair), pair.size());
    bool &leftNext = ascii == '"' ? s->doubleQuoteLeft : s->singleQuoteLeft;
    std::string chosen(leftNext ? pair.substr(0, first) : pair.substr(first));
    leftNext = !leftNext;
    return chosen;
  }
  return mapped;
}

bool WeType::commitSymbol(InputContext *ic, State *s, char ascii,
                          bool asciiMode) {
  if (!punctuationEntry(ascii))
    return false;
  ic->commitString(resolveSymbol(s, ascii, asciiMode));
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
  if (passwordBlocked(ic))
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
      passwordBlocked(ic))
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

class Factory : public AddonFactory {
  AddonInstance *create(AddonManager *m) override {
    return new WeType(m->instance());
  }
};

} // namespace wetypex

FCITX_ADDON_FACTORY(wetypex::Factory)
