#include "text_helpers.hpp"
#include "wetype.hpp"
#include <algorithm>
#include <fcitx-utils/capabilityflags.h>
#include <fcitx-utils/misc.h>
#include <fcitx-utils/utf8.h>
#include <fcitx/globalconfig.h>
#include <fcitx/inputpanel.h>

namespace wetypex {
using namespace fcitx;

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

  if (composing &&
      handleNavigationKey(ic, s, key, sym, keypadOperator, address, e))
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

} // namespace wetypex
