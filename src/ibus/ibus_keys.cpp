#include "../frontend/key_binding.hpp"
#include "../frontend/punctuation.hpp"
#include "engine_manager.hpp"
#include "ibus_engine_internal.hpp"
#include <string>
#include <vector>

namespace fe = wetypex::frontend;

namespace wetypex::ibus_frontend {

namespace {

uint32_t ibusModsToFrontend(guint state) {
  uint32_t mods = fe::ModNone;
  if (state & IBUS_SHIFT_MASK)
    mods |= fe::ModShift;
  if (state & IBUS_CONTROL_MASK)
    mods |= fe::ModControl;
  if (state & IBUS_MOD1_MASK)
    mods |= fe::ModAlt;
  if (state & (IBUS_SUPER_MASK | IBUS_MOD4_MASK))
    mods |= fe::ModSuper;
  return mods;
}

bool selectByKey(WeTypeIBusEngine *engine, int pageIndex = -1) {
  auto *d = engine->data;
  auto *s = &d->session;
  const int pageSize = EngineManager::instance().settings().pageSize;
  if (pageIndex >= pageSize)
    return false;
  if (s->selectionPending)
    return true;
  if (s->inputSeq > s->applied) {
    const unsigned index =
        pageIndex < 0 ? unsigned(s->candidateCursor)
                      : unsigned(s->candidatePage * pageSize + pageIndex);
    selectCandidate(engine, index);
    return true;
  }
  const guint total =
      ibus_lookup_table_get_number_of_candidates(d->lookupTable);
  if (total > 0) {
    const int pageBegin = s->candidatePage * pageSize;
    const int index =
        pageIndex < 0 ? s->candidateCursor : (pageBegin + pageIndex);
    if (index >= 0 && guint(index) < total) {
      selectCandidate(engine, unsigned(index), int64_t(s->revision));
      return true;
    }
  }
  if (pageIndex < 0 && !s->preedit.empty()) {
    sendBackend(engine, "raw");
    return true;
  }
  return false;
}

bool deferUntilCandidates(WeTypeIBusEngine *engine, guint keyval, guint keycode,
                          guint state) {
  auto *d = engine->data;
  if (d->session.inputSeq <= d->session.applied)
    return false;
  d->deferredKeys.push_back({keyval, keycode, state});
  d->session.selectionPending = true;
  return true;
}

void typeCharacter(WeTypeIBusEngine *engine, char ch) {
  engine->data->session.insertPreeditChar(ch);
  sendBackend(engine, "key", std::string(1, ch));
  updatePanel(engine);
}

bool handleModifierAndShortcuts(WeTypeIBusEngine *engine, guint keyval,
                                guint keycode, guint state, uint32_t sym,
                                uint32_t mods, bool isRelease, bool isModifier,
                                gboolean &consumed) {
  auto *d = engine->data;
  auto *s = &d->session;
  const auto &settings = EngineManager::instance().settings();
  auto &backend = EngineManager::instance().backend();

  if (!d->replayingKeys) {
    const uint8_t shift =
        sym == IBUS_KEY_Shift_L ? 1 : (sym == IBUS_KEY_Shift_R ? 2 : 0);
    if (shift) {
      if (isRelease)
        s->pressedShifts &= ~shift;
      else
        s->pressedShifts |= shift;
    }
  }
  if (s->selectionPending && (sym != IBUS_KEY_Escape || d->replayingKeys)) {
    d->deferredKeys.push_back({keyval, keycode, state});
    consumed = TRUE;
    return true;
  }
  if (isRelease) {
    const auto pressed = d->modifierCandidate;
    const bool releasedModifier =
        pressed.isModifier() && fe::isReleaseOfModifier(pressed, sym, mods);
    if ((sym == IBUS_KEY_Shift_L || sym == IBUS_KEY_Shift_R) &&
        s->pressedShifts) {
      d->modifierCandidate = fe::KeySpec{};
      consumed = FALSE;
      return true;
    }
    if (releasedModifier &&
        fe::matchesKey(d->languageSwitchKeys, pressed.sym, pressed.mods)) {
      switchLanguage(engine);
      d->modifierCandidate = fe::KeySpec{};
      consumed = TRUE;
      return true;
    }
    if (releasedModifier)
      d->modifierCandidate = fe::KeySpec{};
    consumed = FALSE;
    return true;
  }
  if (isModifier) {
    d->modifierCandidate = fe::matchesKey(d->languageSwitchKeys, sym, mods)
                               ? fe::KeySpec{sym, mods}
                               : fe::KeySpec{};
    consumed = FALSE;
    return true;
  }

  d->modifierCandidate = fe::KeySpec{};
  if (fe::matchesKey(d->languageSwitchKeys, sym, mods)) {
    switchLanguage(engine);
    consumed = TRUE;
    return true;
  }
  if (settings.traditionalSwitch &&
      fe::matchesKey(d->traditionalSwitchKeys, sym, mods)) {
    s->traditional = !s->traditional;
    if (backend.running())
      sendBackend(engine, "reconfigure");
    updateProperties(engine);
    consumed = TRUE;
    return true;
  }
  if (settings.halfFullSwitch && fe::matchesKey(d->halfFullKeys, sym, mods)) {
    s->fullWidth = !s->fullWidth;
    updateProperties(engine);
    consumed = TRUE;
    return true;
  }
  return false;
}

bool handleNavigationKey(WeTypeIBusEngine *engine, guint keyval, guint keycode,
                         guint state, uint32_t sym, uint32_t mods,
                         bool keypadOperator) {
  auto *d = engine->data;
  auto *s = &d->session;
  const guint total =
      ibus_lookup_table_get_number_of_candidates(d->lookupTable);
  const bool pageDown =
      sym == IBUS_KEY_Page_Down || (!keypadOperator && sym == IBUS_KEY_equal) ||
      sym == IBUS_KEY_bracketright;
  const bool pageUp =
      sym == IBUS_KEY_Page_Up || (!keypadOperator && sym == IBUS_KEY_minus) ||
      sym == IBUS_KEY_bracketleft;
  const bool prevCand = sym == IBUS_KEY_Up;
  const bool nextCand = sym == IBUS_KEY_Down;
  const bool horizNav =
      mods == fe::ModNone && (sym == IBUS_KEY_Left || sym == IBUS_KEY_Right);

  if (horizNav && deferUntilCandidates(engine, keyval, keycode, state))
    return true;

  const bool candidateNav =
      horizNav && total > 0 &&
      ((sym == IBUS_KEY_Left &&
        ibus_lookup_table_get_cursor_pos(d->lookupTable) > 0) ||
       (sym == IBUS_KEY_Right && s->cursor >= s->preedit.size()));
  if (candidateNav) {
    moveHorizontalCandidate(engine, sym == IBUS_KEY_Right);
    ibus_engine_update_lookup_table(IBUS_ENGINE(engine), d->lookupTable, TRUE);
    return true;
  }
  if (sym == IBUS_KEY_Left || sym == IBUS_KEY_Right || sym == IBUS_KEY_Home ||
      sym == IBUS_KEY_End) {
    const size_t target = s->computeCursorTarget(sym);
    if (target != s->cursor) {
      s->cursor = target;
      s->clearDisplay();
      sendBackend(engine, "move", "", 0, -1, int64_t(target));
      updatePanel(engine);
    }
    return true;
  }
  if (pageDown || pageUp) {
    if (total > 0) {
      if (pageDown)
        ibus_lookup_table_page_down(d->lookupTable);
      else
        ibus_lookup_table_page_up(d->lookupTable);
      syncCursorFromTable(engine);
      ibus_engine_update_lookup_table(IBUS_ENGINE(engine), d->lookupTable,
                                      TRUE);
    }
    return true;
  }
  if (total > 0 && (prevCand || nextCand)) {
    if (prevCand)
      ibus_lookup_table_cursor_up(d->lookupTable);
    else
      ibus_lookup_table_cursor_down(d->lookupTable);
    syncCursorFromTable(engine);
    ibus_engine_update_lookup_table(IBUS_ENGINE(engine), d->lookupTable, TRUE);
    return true;
  }
  return false;
}

bool handleEditingKey(WeTypeIBusEngine *engine, uint32_t sym) {
  auto *d = engine->data;
  auto *s = &d->session;
  if (s->editableBegin &&
      (sym == IBUS_KEY_BackSpace || sym == IBUS_KEY_Delete)) {
    const bool backward = sym == IBUS_KEY_BackSpace;
    if ((backward || s->cursor < s->preedit.size()) &&
        sendBackend(engine, backward ? "backspace" : "delete"))
      s->selectionPending = true;
    return true;
  }
  if (sym == IBUS_KEY_BackSpace) {
    s->erasePreeditBackspace();
    sendBackend(engine, "backspace");
    updatePanel(engine);
    return true;
  }
  if (sym == IBUS_KEY_Delete) {
    if (s->erasePreeditDelete()) {
      sendBackend(engine, "delete");
      updatePanel(engine);
    }
    return true;
  }
  if (sym == IBUS_KEY_Escape || sym == IBUS_KEY_Return ||
      sym == IBUS_KEY_KP_Enter) {
    const bool reset = sym == IBUS_KEY_Escape;
    const bool sent = sendBackend(engine, reset ? "reset" : "raw");
    if (reset || !sent) {
      s->resetComposition();
      ibus_lookup_table_clear(d->lookupTable);
      updatePanel(engine);
    }
    return true;
  }
  return false;
}

gboolean handleCharacterAndPunctuation(WeTypeIBusEngine *engine, uint32_t sym,
                                       bool keypadOperator, bool composing) {
  auto *d = engine->data;
  auto *s = &d->session;
  const bool lower = sym >= IBUS_KEY_a && sym <= IBUS_KEY_z;
  const bool upper = sym >= IBUS_KEY_A && sym <= IBUS_KEY_Z;
  const bool digit = sym >= IBUS_KEY_0 && sym <= IBUS_KEY_9;
  const bool ascii = sym >= 0x20 && sym <= 0x7e;
  const char asciiChar = ascii ? char(sym) : 0;
  const auto *entry = ascii ? fe::punctuationEntry(asciiChar) : nullptr;

  if (keypadOperator) {
    const auto literal = s->fullWidth ? fe::toFullWidthAscii(asciiChar)
                                      : std::string(1, asciiChar);
    if (composing)
      sendBackend(engine, "punctuation", std::string(1, asciiChar), 0, -1, -1,
                  literal);
    else
      commitString(engine, literal);
    return TRUE;
  }
  const bool separator = composing && sym == IBUS_KEY_apostrophe;
  if (!composing && s->fullWidth &&
      (upper || digit || sym == IBUS_KEY_space)) {
    commitString(engine, fe::toFullWidthAscii(asciiChar));
    return TRUE;
  }
  if (!composing && entry)
    return commitSymbol(engine, asciiChar, false) ? TRUE : FALSE;
  if (composing && entry && !separator) {
    sendBackend(engine, "punctuation", std::string(1, asciiChar), 0, -1, -1,
                s->resolveSymbol(asciiChar, d->chinesePunctuation, false));
    return TRUE;
  }
  if (lower || upper || separator) {
    typeCharacter(engine, asciiChar);
    return TRUE;
  }
  return FALSE;
}

} // namespace

void refreshKeyCaches(EngineData *d) {
  const auto &settings = EngineManager::instance().settings();
  d->languageSwitchKeys = fe::parseKeyList(settings.languageSwitchKeys);
  d->halfFullKeys = fe::parseKeyList(settings.halfFullKeys);
  d->traditionalSwitchKeys = fe::parseKeyList(settings.traditionalSwitchKeys);
}

void selectCandidate(WeTypeIBusEngine *engine, unsigned index,
                     int64_t revision) {
  auto *d = engine->data;
  auto *s = &d->session;
  if (s->selectionPending || !s->active || !d->focused ||
      isPasswordBlocked(engine))
    return;
  if (revision >= 0) {
    const guint total =
        ibus_lookup_table_get_number_of_candidates(d->lookupTable);
    if (index >= total)
      return;
  }
  if (revision < 0 && s->preedit.empty())
    return;
  sendBackend(engine, "select", "", int(index), revision);
}

void switchLanguage(WeTypeIBusEngine *engine) {
  auto *d = engine->data;
  auto *s = &d->session;
  if (!s->preedit.empty() || s->inputSeq > s->applied) {
    if (!sendBackend(engine, "raw")) {
      if (!s->preedit.empty())
        commitString(engine, s->preedit);
      ++s->epoch;
      s->selectionPending = false;
      d->deferredKeys.clear();
      s->resetComposition();
    }
  } else {
    s->resetComposition();
  }
  s->english = !s->english;
  d->modifierCandidate = fe::KeySpec{};
  if (!s->selectionPending) {
    ibus_lookup_table_clear(d->lookupTable);
    updatePanel(engine);
  }
  updateProperties(engine);
}

void replayDeferredKeys(WeTypeIBusEngine *engine,
                        std::vector<DeferredIBusKey> keys) {
  auto *d = engine->data;
  g_object_ref(engine);
  const bool prevReplay = d->replayingKeys;
  d->replayingKeys = true;
  for (const auto &item : keys) {
    if (!d->focused || !d->session.active || isPasswordBlocked(engine))
      break;
    if (!processKeyEvent(engine, item.keyval, item.keycode, item.state))
      ibus_engine_forward_key_event(IBUS_ENGINE(engine), item.keyval,
                                    item.keycode, item.state);
  }
  d->replayingKeys = prevReplay;
  g_object_unref(engine);
}

gboolean processKeyEvent(WeTypeIBusEngine *engine, guint keyval, guint keycode,
                         guint state) {
  auto *d = engine->data;
  auto *s = &d->session;
  auto &backend = EngineManager::instance().backend();

  if (!s->active || isPasswordBlocked(engine))
    return FALSE;

  const bool isRelease = (state & IBUS_RELEASE_MASK) != 0;
  const uint32_t mods = ibusModsToFrontend(state);
  uint32_t sym = uint32_t(keyval);
  const bool keypadOperator = fe::normalizeKeypadKeysym(sym);
  const bool isModifier = fe::modifierBitForKeysym(sym) != fe::ModNone;

  gboolean consumed = FALSE;
  if (handleModifierAndShortcuts(engine, keyval, keycode, state, sym, mods,
                                 isRelease, isModifier, consumed))
    return consumed;

  const bool commandModifiers =
      (mods & (fe::ModControl | fe::ModAlt | fe::ModSuper)) != 0;
  const bool composing = !s->preedit.empty();
  if (commandModifiers)
    return FALSE;

  if (s->english) {
    if (s->fullWidth && sym >= 0x20 && sym <= 0x7e) {
      const char ascii = char(sym);
      if (!commitSymbol(engine, ascii, true))
        commitString(engine, fe::toFullWidthAscii(ascii));
      return TRUE;
    }
    return FALSE;
  }

  if (backend.failed()) {
    if (composing && sym == IBUS_KEY_Return) {
      commitString(engine, s->preedit);
      s->resetComposition();
      clearUi(engine);
      return TRUE;
    }
    return FALSE;
  }

  if (composing && handleNavigationKey(engine, keyval, keycode, state, sym,
                                       mods, keypadOperator))
    return TRUE;
  if (composing &&
      (sym == IBUS_KEY_space || (sym >= IBUS_KEY_1 && sym <= IBUS_KEY_9))) {
    if (selectByKey(engine, sym == IBUS_KEY_space ? -1 : int(sym - IBUS_KEY_1)))
      return TRUE;
  }
  if (composing && handleEditingKey(engine, sym))
    return TRUE;
  return handleCharacterAndPunctuation(engine, sym, keypadOperator, composing);
}

} // namespace wetypex::ibus_frontend
