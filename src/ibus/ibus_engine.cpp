#include "ibus_engine.hpp"
#include "../frontend/key_binding.hpp"
#include "../frontend/punctuation.hpp"
#include "../frontend/session_state.hpp"
#include "engine_manager.hpp"
#include <algorithm>
#include <string>
#include <vector>

namespace fe = wetypex::frontend;
using wetypex::ibus_frontend::EngineManager;

namespace {

struct DeferredIBusKey {
  guint keyval;
  guint keycode;
  guint state;
};

constexpr const char *kPropMode = "InputMode";
constexpr const char *kPropPunctuation = "WeType.Punctuation";
constexpr const char *kPropFullWidth = "WeType.FullWidth";
constexpr const char *kPropTraditional = "WeType.Traditional";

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

bool isPasswordPurpose(guint purpose) {
  return purpose == IBUS_INPUT_PURPOSE_PASSWORD ||
         purpose == IBUS_INPUT_PURPOSE_PIN;
}

guint utf8CharIndex(const std::string &text, size_t byteOffset) {
  const size_t clamped = std::min(byteOffset, text.size());
  return guint(g_utf8_strlen(text.c_str(), gssize(clamped)));
}

IBusText *makeText(const std::string &text) {
  return ibus_text_new_from_string(text.c_str());
}

struct EngineData {
  fe::SessionState session;
  std::vector<fe::KeySpec> languageSwitchKeys;
  std::vector<fe::KeySpec> halfFullKeys;
  std::vector<fe::KeySpec> traditionalSwitchKeys;
  fe::KeySpec modifierCandidate;
  std::vector<DeferredIBusKey> deferredKeys;
  bool focused = false;
  bool replayingKeys = false;
  bool passwordPurpose = false;
  bool chinesePunctuation = true;
  bool propsRegistered = false;
  IBusLookupTable *lookupTable = nullptr;
  IBusPropList *propList = nullptr;
  IBusProperty *propMode = nullptr;
  IBusProperty *propPunctuation = nullptr;
  IBusProperty *propFullWidth = nullptr;
  IBusProperty *propTraditional = nullptr;

  explicit EngineData(uint64_t id) : session(id) {}

  ~EngineData() {
    if (lookupTable)
      g_object_unref(lookupTable);
    if (propList)
      g_object_unref(propList);
  }
};

} // namespace

struct _WeTypeIBusEngine {
  IBusEngine parent;
  EngineData *data;
};

G_DEFINE_TYPE(WeTypeIBusEngine, wetype_ibus_engine, IBUS_TYPE_ENGINE)

namespace {

bool isPasswordBlocked(WeTypeIBusEngine *engine) {
  return EngineManager::instance().settings().passwordProtection &&
         engine->data->passwordPurpose;
}

bool inlinePreeditEnabled(WeTypeIBusEngine *engine) {
  const auto &settings = EngineManager::instance().settings();
  return settings.preeditPosition != fe::PreeditPosition::Candidate &&
         (IBUS_ENGINE(engine)->client_capabilities & IBUS_CAP_PREEDIT_TEXT);
}

void refreshKeyCaches(EngineData *d) {
  const auto &settings = EngineManager::instance().settings();
  d->languageSwitchKeys = fe::parseKeyList(settings.languageSwitchKeys);
  d->halfFullKeys = fe::parseKeyList(settings.halfFullKeys);
  d->traditionalSwitchKeys = fe::parseKeyList(settings.traditionalSwitchKeys);
}

void updateProperties(WeTypeIBusEngine *engine, bool initial = false) {
  auto *d = engine->data;
  auto *ibus = IBUS_ENGINE(engine);
  if (!d->propList)
    return;

  const auto &s = d->session;
  const char *symbol = s.english ? "a" : (s.traditional ? "繁" : "中");
  const char *icon = s.english
                         ? "wetypex-slim-en"
                         : (s.traditional ? "wetypex-slim-traditional"
                                          : "wetypex-slim-zh");
  const auto modeDesc = fe::formatModeDescription(
      s.english, s.traditional, s.fullWidth, d->chinesePunctuation);

  ibus_property_set_symbol(d->propMode, makeText(symbol));
  ibus_property_set_icon(d->propMode, icon);
  ibus_property_set_label(d->propMode, makeText(modeDesc));

  ibus_property_set_state(
      d->propPunctuation,
      d->chinesePunctuation ? PROP_STATE_CHECKED : PROP_STATE_UNCHECKED);
  ibus_property_set_state(
      d->propFullWidth,
      s.fullWidth ? PROP_STATE_CHECKED : PROP_STATE_UNCHECKED);
  ibus_property_set_state(
      d->propTraditional,
      s.traditional ? PROP_STATE_CHECKED : PROP_STATE_UNCHECKED);

  if (initial || !d->propsRegistered) {
    ibus_engine_register_properties(ibus, d->propList);
    d->propsRegistered = true;
  } else {
    ibus_engine_update_property(ibus, d->propMode);
    ibus_engine_update_property(ibus, d->propPunctuation);
    ibus_engine_update_property(ibus, d->propFullWidth);
    ibus_engine_update_property(ibus, d->propTraditional);
  }
}

void initProperties(EngineData *d) {
  d->propList = ibus_prop_list_new();
  g_object_ref_sink(d->propList);

  d->propMode = ibus_property_new(
      kPropMode, PROP_TYPE_NORMAL, makeText("中文 · 简体"), "wetypex-slim-zh",
      makeText("切换中英文"), TRUE, TRUE, PROP_STATE_UNCHECKED, nullptr);
  ibus_property_set_symbol(d->propMode, makeText("中"));
  ibus_prop_list_append(d->propList, d->propMode);

  d->propPunctuation = ibus_property_new(
      kPropPunctuation, PROP_TYPE_TOGGLE, makeText("中文标点"), nullptr,
      makeText("切换中文/英文标点"), TRUE, TRUE, PROP_STATE_CHECKED, nullptr);
  ibus_prop_list_append(d->propList, d->propPunctuation);

  d->propFullWidth = ibus_property_new(
      kPropFullWidth, PROP_TYPE_TOGGLE, makeText("全角输入"), nullptr,
      makeText("切换全角/半角输入"), TRUE, TRUE, PROP_STATE_UNCHECKED, nullptr);
  ibus_prop_list_append(d->propList, d->propFullWidth);

  d->propTraditional = ibus_property_new(
      kPropTraditional, PROP_TYPE_TOGGLE, makeText("繁体输出"), nullptr,
      makeText("切换简体/繁体输出"), TRUE, TRUE, PROP_STATE_UNCHECKED, nullptr);
  ibus_prop_list_append(d->propList, d->propTraditional);
}

void clearUi(WeTypeIBusEngine *engine) {
  auto *d = engine->data;
  auto *ibus = IBUS_ENGINE(engine);
  ibus_lookup_table_clear(d->lookupTable);
  ibus_engine_hide_lookup_table(ibus);
  ibus_engine_hide_preedit_text(ibus);
  ibus_engine_hide_auxiliary_text(ibus);
}

void updatePanel(WeTypeIBusEngine *engine) {
  auto *d = engine->data;
  auto *s = &d->session;
  auto *ibus = IBUS_ENGINE(engine);
  auto &mgr = EngineManager::instance();
  auto &backend = mgr.backend();

  if (s->selectionPending && s->seq > s->applied && !backend.failed()) {
    s->initialPanelDeadline = 0;
    return;
  }

  const bool inlinePreedit = inlinePreeditEnabled(engine);
  const bool pendingSpelling =
      !s->preedit.empty() && s->inputSeq > s->applied && !backend.failed();
  const guint existingCandidates =
      ibus_lookup_table_get_number_of_candidates(d->lookupTable);
  const bool keepCandidates = pendingSpelling && existingCandidates > 0;
  if (keepCandidates) {
    s->initialPanelDeadline = 0;
    if (inlinePreedit) {
      const bool nativeSpelling = !s->displayPreedit.empty();
      const auto &spelling = nativeSpelling ? s->displayPreedit : s->preedit;
      const size_t byteCursor = std::min(
          spelling.size(), nativeSpelling ? s->displayCursor : s->cursor);
      IBusText *text = makeText(spelling);
      ibus_engine_update_preedit_text_with_mode(
          ibus, text, utf8CharIndex(spelling, byteCursor), !spelling.empty(),
          IBUS_ENGINE_PREEDIT_COMMIT);
    }
    return;
  }

  if (pendingSpelling && !inlinePreedit &&
      s->initialPanelInputSeq != s->inputSeq) {
    const uint64_t nowUs = fe::monotonicNowUs();
    if (!s->initialPanelDeadline) {
      s->initialPanelDeadline = nowUs + 16000;
      mgr.schedulePanelWake(16);
    }
    if (nowUs < s->initialPanelDeadline)
      return;
    s->initialPanelInputSeq = s->inputSeq;
    s->initialPanelDeadline = 0;
  } else {
    s->initialPanelDeadline = 0;
  }

  const bool hasDisplay = !s->displayPreedit.empty();
  const std::string &displayed = hasDisplay ? s->displayPreedit : s->preedit;
  const size_t byteCursor =
      std::min(hasDisplay ? s->displayCursor : s->cursor, displayed.size());

  if (inlinePreedit) {
    if (displayed.empty()) {
      ibus_engine_hide_preedit_text(ibus);
    } else {
      IBusText *text = makeText(displayed);
      ibus_engine_update_preedit_text_with_mode(
          ibus, text, utf8CharIndex(displayed, byteCursor), TRUE,
          IBUS_ENGINE_PREEDIT_COMMIT);
    }
    if (!displayed.empty() && (backend.failed() || !backend.ready())) {
      const char *status =
          backend.failed() ? "WeTypeX 核心正在恢复…" : "WeTypeX 核心启动中…";
      ibus_engine_update_auxiliary_text(ibus, makeText(status), TRUE);
    } else {
      ibus_engine_hide_auxiliary_text(ibus);
    }
  } else {
    ibus_engine_hide_preedit_text(ibus);
    std::string aux = displayed;
    if (!displayed.empty() && (backend.failed() || !backend.ready())) {
      aux += backend.failed() ? "  [WeTypeX 核心正在恢复…]"
                              : "  [WeTypeX 核心启动中…]";
    }
    if (aux.empty())
      ibus_engine_hide_auxiliary_text(ibus);
    else
      ibus_engine_update_auxiliary_text(ibus, makeText(aux), TRUE);
  }

  if (s->preedit.empty() ||
      ibus_lookup_table_get_number_of_candidates(d->lookupTable) == 0) {
    ibus_lookup_table_clear(d->lookupTable);
    ibus_engine_hide_lookup_table(ibus);
  } else {
    ibus_engine_update_lookup_table(ibus, d->lookupTable, TRUE);
  }
}

void updateCandidates(WeTypeIBusEngine *engine) {
  auto *d = engine->data;
  auto *s = &d->session;
  const auto &settings = EngineManager::instance().settings();
  auto *table = d->lookupTable;

  ibus_lookup_table_clear(table);
  ibus_lookup_table_set_page_size(table, guint(settings.pageSize));
  ibus_lookup_table_set_orientation(
      table, settings.vertical ? IBUS_ORIENTATION_VERTICAL
                               : IBUS_ORIENTATION_HORIZONTAL);
  for (int i = 0; i < 9; ++i) {
    char label[2] = {char('1' + i), '\0'};
    ibus_lookup_table_set_label(table, guint(i), makeText(label));
  }

  if (s->preedit.empty())
    return;

  auto *candidates = s->candidates.get();
  auto *cloudFlags = s->cloudFlags.get();
  const size_t count =
      std::min<size_t>(50, fe::candidateArraySize(candidates));
  int appended = 0;
  for (size_t i = 0; i < count; ++i) {
    auto *v = json_object_array_get_idx(candidates, i);
    if (!json_object_is_type(v, json_type_string) ||
        !json_object_get_string_len(v))
      continue;
    std::string display;
    if (fe::candidateArraySize(cloudFlags) > i &&
        json_object_get_boolean(json_object_array_get_idx(cloudFlags, i)))
      display += "☁";
    display.append(json_object_get_string(v), json_object_get_string_len(v));
    ibus_lookup_table_append_candidate(table, makeText(display));
    ++appended;
  }

  if (appended > 0) {
    const int pageSize = std::max(1, settings.pageSize);
    const int totalPages = (appended + pageSize - 1) / pageSize;
    s->candidatePage = std::clamp(s->candidatePage, 0, totalPages - 1);
    const int pageBegin = s->candidatePage * pageSize;
    const int pageEnd = std::min(pageBegin + pageSize, appended);
    s->candidateCursor = std::clamp(s->candidateCursor, pageBegin,
                                    std::max(pageBegin, pageEnd - 1));
    ibus_lookup_table_set_cursor_pos(table, guint(s->candidateCursor));
  }
}

void syncCursorFromTable(WeTypeIBusEngine *engine) {
  auto *d = engine->data;
  auto *s = &d->session;
  const int pageSize = std::max(1, EngineManager::instance().settings().pageSize);
  const int pos = int(ibus_lookup_table_get_cursor_pos(d->lookupTable));
  s->candidateCursor = pos;
  s->candidatePage = pos / pageSize;
}

bool sendBackend(WeTypeIBusEngine *engine, const char *op,
                 const std::string &key = "", int index = 0,
                 int64_t revision = -1, int64_t cursor = -1,
                 const std::string &mapped = {}) {
  auto *d = engine->data;
  auto *s = &d->session;
  auto &backend = EngineManager::instance().backend();
  if (s->beginSend(op))
    d->deferredKeys.clear();
  if (!backend.running() && !backend.start()) {
    backend.markFailed();
    backend.scheduleRestart();
    updatePanel(engine);
    return false;
  }
  const auto request = s->buildRequest(
      op, key, index, revision, cursor, mapped, d->chinesePunctuation);
  if (!backend.send(request))
    return false;
  s->finishSend(op);
  return true;
}

void commitString(WeTypeIBusEngine *engine, const std::string &text) {
  if (!text.empty())
    ibus_engine_commit_text(IBUS_ENGINE(engine), makeText(text));
}

bool commitSymbol(WeTypeIBusEngine *engine, char ascii, bool asciiMode) {
  if (!fe::punctuationEntry(ascii))
    return false;
  auto *d = engine->data;
  commitString(engine, d->session.resolveSymbol(ascii, d->chinesePunctuation,
                                                asciiMode));
  return true;
}

void selectCandidate(WeTypeIBusEngine *engine, unsigned index,
                     int64_t revision = -1) {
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

bool deferUntilCandidates(WeTypeIBusEngine *engine, guint keyval, guint keycode,
                          guint state) {
  auto *d = engine->data;
  if (d->session.inputSeq <= d->session.applied)
    return false;
  d->deferredKeys.push_back({keyval, keycode, state});
  d->session.selectionPending = true;
  return true;
}

void moveHorizontalCandidate(WeTypeIBusEngine *engine, bool next) {
  auto *d = engine->data;
  auto *table = d->lookupTable;
  const int total = int(ibus_lookup_table_get_number_of_candidates(table));
  if (total <= 0)
    return;
  const int pageSize = std::max(1, EngineManager::instance().settings().pageSize);
  const int cur = int(ibus_lookup_table_get_cursor_pos(table));
  const int curPage = cur / pageSize;
  const int pageBegin = curPage * pageSize;
  const int pageEnd = std::min(pageBegin + pageSize, total);
  if (next && cur + 1 < pageEnd) {
    ibus_lookup_table_set_cursor_pos(table, guint(cur + 1));
  } else if (next && pageEnd < total) {
    ibus_lookup_table_set_cursor_pos(table, guint(pageEnd));
  } else if (!next && cur > pageBegin) {
    ibus_lookup_table_set_cursor_pos(table, guint(cur - 1));
  } else if (!next && pageBegin > 0) {
    ibus_lookup_table_set_cursor_pos(table, guint(pageBegin - 1));
  }
  syncCursorFromTable(engine);
}

void typeCharacter(WeTypeIBusEngine *engine, char ch) {
  engine->data->session.insertPreeditChar(ch);
  sendBackend(engine, "key", std::string(1, ch));
  updatePanel(engine);
}

void resetLocalState(WeTypeIBusEngine *engine, bool sendReset) {
  auto *d = engine->data;
  auto *s = &d->session;
  s->pressedShifts = 0;
  d->modifierCandidate = fe::KeySpec{};
  s->selectionPending = false;
  d->deferredKeys.clear();
  ++s->epoch;
  s->initialPanelDeadline = 0;
  s->resetComposition();
  clearUi(engine);
  if (sendReset && EngineManager::instance().backend().running())
    sendBackend(engine, "reset");
}

gboolean processKeyEventInternal(WeTypeIBusEngine *engine, guint keyval,
                                 guint keycode, guint state);

void replayDeferredKeys(WeTypeIBusEngine *engine,
                        std::vector<DeferredIBusKey> keys) {
  auto *d = engine->data;
  g_object_ref(engine);
  const bool prevReplay = d->replayingKeys;
  d->replayingKeys = true;
  for (const auto &item : keys) {
    if (!d->focused || !d->session.active || isPasswordBlocked(engine))
      break;
    if (!processKeyEventInternal(engine, item.keyval, item.keycode, item.state))
      ibus_engine_forward_key_event(IBUS_ENGINE(engine), item.keyval,
                                    item.keycode, item.state);
  }
  d->replayingKeys = prevReplay;
  g_object_unref(engine);
}

gboolean processKeyEventInternal(WeTypeIBusEngine *engine, guint keyval,
                                 guint keycode, guint state) {
  auto *d = engine->data;
  auto *s = &d->session;
  const auto &settings = EngineManager::instance().settings();
  auto &backend = EngineManager::instance().backend();

  if (!s->active || isPasswordBlocked(engine))
    return FALSE;

  const bool isRelease = (state & IBUS_RELEASE_MASK) != 0;
  const uint32_t mods = ibusModsToFrontend(state);
  uint32_t sym = uint32_t(keyval);
  const bool keypadOperator = fe::normalizeKeypadKeysym(sym);
  const bool isModifier = fe::modifierBitForKeysym(sym) != fe::ModNone;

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
    return TRUE;
  }

  if (isRelease) {
    const auto pressed = d->modifierCandidate;
    const bool releasedModifier =
        pressed.isModifier() && fe::isReleaseOfModifier(pressed, sym, mods);
    if ((sym == IBUS_KEY_Shift_L || sym == IBUS_KEY_Shift_R) &&
        s->pressedShifts) {
      d->modifierCandidate = fe::KeySpec{};
      return FALSE;
    }
    if (releasedModifier &&
        fe::matchesKey(d->languageSwitchKeys, pressed.sym, pressed.mods)) {
      switchLanguage(engine);
      d->modifierCandidate = fe::KeySpec{};
      return TRUE;
    }
    if (releasedModifier)
      d->modifierCandidate = fe::KeySpec{};
    return FALSE;
  }

  if (isModifier) {
    d->modifierCandidate = fe::matchesKey(d->languageSwitchKeys, sym, mods)
                               ? fe::KeySpec{sym, mods}
                               : fe::KeySpec{};
    return FALSE;
  }

  d->modifierCandidate = fe::KeySpec{};
  if (fe::matchesKey(d->languageSwitchKeys, sym, mods)) {
    switchLanguage(engine);
    return TRUE;
  }
  if (settings.traditionalSwitch &&
      fe::matchesKey(d->traditionalSwitchKeys, sym, mods)) {
    s->traditional = !s->traditional;
    if (backend.running())
      sendBackend(engine, "reconfigure");
    updateProperties(engine);
    return TRUE;
  }
  if (settings.halfFullSwitch && fe::matchesKey(d->halfFullKeys, sym, mods)) {
    s->fullWidth = !s->fullWidth;
    updateProperties(engine);
    return TRUE;
  }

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

  if (composing) {
    const guint total =
        ibus_lookup_table_get_number_of_candidates(d->lookupTable);
    const bool pageDown =
        sym == IBUS_KEY_Page_Down ||
        (!keypadOperator && sym == IBUS_KEY_equal) ||
        sym == IBUS_KEY_bracketright;
    const bool pageUp =
        sym == IBUS_KEY_Page_Up || (!keypadOperator && sym == IBUS_KEY_minus) ||
        sym == IBUS_KEY_bracketleft;
    const bool prevCand = sym == IBUS_KEY_Up;
    const bool nextCand = sym == IBUS_KEY_Down;
    const bool horizNav =
        mods == fe::ModNone && (sym == IBUS_KEY_Left || sym == IBUS_KEY_Right);

    if (horizNav && deferUntilCandidates(engine, keyval, keycode, state))
      return TRUE;

    const bool candidateNav =
        horizNav && total > 0 &&
        ((sym == IBUS_KEY_Left &&
          ibus_lookup_table_get_cursor_pos(d->lookupTable) > 0) ||
         (sym == IBUS_KEY_Right && s->cursor >= s->preedit.size()));
    if (candidateNav) {
      moveHorizontalCandidate(engine, sym == IBUS_KEY_Right);
      ibus_engine_update_lookup_table(IBUS_ENGINE(engine), d->lookupTable,
                                      TRUE);
      return TRUE;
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
      return TRUE;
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
      return TRUE;
    }
    if (total > 0 && (prevCand || nextCand)) {
      if (prevCand)
        ibus_lookup_table_cursor_up(d->lookupTable);
      else
        ibus_lookup_table_cursor_down(d->lookupTable);
      syncCursorFromTable(engine);
      ibus_engine_update_lookup_table(IBUS_ENGINE(engine), d->lookupTable,
                                      TRUE);
      return TRUE;
    }
    if (sym == IBUS_KEY_space || (sym >= IBUS_KEY_1 && sym <= IBUS_KEY_9)) {
      if (selectByKey(engine,
                      sym == IBUS_KEY_space ? -1 : int(sym - IBUS_KEY_1)))
        return TRUE;
    }
    if (s->editableBegin &&
        (sym == IBUS_KEY_BackSpace || sym == IBUS_KEY_Delete)) {
      const bool backward = sym == IBUS_KEY_BackSpace;
      if ((backward || s->cursor < s->preedit.size()) &&
          sendBackend(engine, backward ? "backspace" : "delete"))
        s->selectionPending = true;
      return TRUE;
    }
    if (sym == IBUS_KEY_BackSpace) {
      s->erasePreeditBackspace();
      sendBackend(engine, "backspace");
      updatePanel(engine);
      return TRUE;
    }
    if (sym == IBUS_KEY_Delete) {
      if (s->erasePreeditDelete()) {
        sendBackend(engine, "delete");
        updatePanel(engine);
      }
      return TRUE;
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
      return TRUE;
    }
  }

  const bool lower = sym >= IBUS_KEY_a && sym <= IBUS_KEY_z;
  const bool upper = sym >= IBUS_KEY_A && sym <= IBUS_KEY_Z;
  const bool digit = sym >= IBUS_KEY_0 && sym <= IBUS_KEY_9;
  const bool ascii = sym >= 0x20 && sym <= 0x7e;
  const char asciiChar = ascii ? char(sym) : 0;
  const auto *entry = ascii ? fe::punctuationEntry(asciiChar) : nullptr;

  if (keypadOperator) {
    const auto literal =
        s->fullWidth ? fe::toFullWidthAscii(asciiChar) : std::string(1, asciiChar);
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
  if (!composing && entry) {
    return commitSymbol(engine, asciiChar, false) ? TRUE : FALSE;
  }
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

// ---------- GObject / IBusEngine vfuncs ----------

void wetype_ibus_engine_enable(IBusEngine *ibus) {
  auto *engine = WETYPE_IBUS_ENGINE(ibus);
  auto *d = engine->data;
  auto &mgr = EngineManager::instance();
  mgr.reloadSettingsIfChanged();
  mgr.ensureBackendForActivation();
  d->chinesePunctuation = mgr.settings().chinesePunctuation;
  refreshKeyCaches(d);
  d->session.english =
      mgr.settings().defaultLanguage == fe::DefaultLanguage::English;
  d->session.languageInitialized = true;
  d->session.active = true;
  updateProperties(engine, true);
}

void wetype_ibus_engine_disable(IBusEngine *ibus) {
  auto *engine = WETYPE_IBUS_ENGINE(ibus);
  engine->data->session.active = false;
  engine->data->focused = false;
  resetLocalState(engine, true);
  if (EngineManager::instance().backend().running())
    sendBackend(engine, "close");
}

void wetype_ibus_engine_focus_in(IBusEngine *ibus) {
  auto *engine = WETYPE_IBUS_ENGINE(ibus);
  auto *d = engine->data;
  auto &mgr = EngineManager::instance();
  mgr.reloadSettingsIfChanged();
  mgr.ensureBackendForActivation();
  guint purpose = 0, hints = 0;
  ibus_engine_get_content_type(ibus, &purpose, &hints);
  d->passwordPurpose = isPasswordPurpose(purpose);
  d->focused = true;
  d->session.active = true;
  if (!d->session.languageInitialized) {
    d->chinesePunctuation = mgr.settings().chinesePunctuation;
    d->session.english =
        mgr.settings().defaultLanguage == fe::DefaultLanguage::English;
    d->session.languageInitialized = true;
  }
  refreshKeyCaches(d);
  updateProperties(engine, true);
  if (!isPasswordBlocked(engine)) {
    updatePanel(engine);
    sendBackend(engine, "open");
  }
}

void wetype_ibus_engine_focus_out(IBusEngine *ibus) {
  auto *engine = WETYPE_IBUS_ENGINE(ibus);
  engine->data->focused = false;
  resetLocalState(engine, true);
}

void wetype_ibus_engine_reset(IBusEngine *ibus) {
  resetLocalState(WETYPE_IBUS_ENGINE(ibus), true);
}

void wetype_ibus_engine_set_content_type(IBusEngine *ibus, guint purpose,
                                         guint) {
  auto *engine = WETYPE_IBUS_ENGINE(ibus);
  const bool wasBlocked = isPasswordBlocked(engine);
  engine->data->passwordPurpose = isPasswordPurpose(purpose);
  if (!wasBlocked && isPasswordBlocked(engine))
    resetLocalState(engine, true);
}

void wetype_ibus_engine_property_activate(IBusEngine *ibus,
                                          const gchar *propName, guint) {
  auto *engine = WETYPE_IBUS_ENGINE(ibus);
  auto *d = engine->data;
  if (!propName)
    return;
  const std::string name(propName);
  if (name == kPropMode) {
    switchLanguage(engine);
  } else if (name == kPropPunctuation) {
    d->chinesePunctuation = !d->chinesePunctuation;
    updateProperties(engine);
  } else if (name == kPropFullWidth) {
    d->session.fullWidth = !d->session.fullWidth;
    updateProperties(engine);
  } else if (name == kPropTraditional) {
    d->session.traditional = !d->session.traditional;
    if (EngineManager::instance().backend().running())
      sendBackend(engine, "reconfigure");
    updateProperties(engine);
  }
}

void wetype_ibus_engine_candidate_clicked(IBusEngine *ibus, guint index,
                                          guint, guint) {
  auto *engine = WETYPE_IBUS_ENGINE(ibus);
  const int pageSize = EngineManager::instance().settings().pageSize;
  const unsigned globalIndex =
      unsigned(engine->data->session.candidatePage * pageSize) + index;
  selectCandidate(engine, globalIndex, int64_t(engine->data->session.revision));
}

void wetype_ibus_engine_page_up(IBusEngine *ibus) {
  auto *engine = WETYPE_IBUS_ENGINE(ibus);
  if (ibus_lookup_table_get_number_of_candidates(engine->data->lookupTable)) {
    ibus_lookup_table_page_up(engine->data->lookupTable);
    syncCursorFromTable(engine);
    ibus_engine_update_lookup_table(ibus, engine->data->lookupTable, TRUE);
  }
}

void wetype_ibus_engine_page_down(IBusEngine *ibus) {
  auto *engine = WETYPE_IBUS_ENGINE(ibus);
  if (ibus_lookup_table_get_number_of_candidates(engine->data->lookupTable)) {
    ibus_lookup_table_page_down(engine->data->lookupTable);
    syncCursorFromTable(engine);
    ibus_engine_update_lookup_table(ibus, engine->data->lookupTable, TRUE);
  }
}

void wetype_ibus_engine_cursor_up(IBusEngine *ibus) {
  auto *engine = WETYPE_IBUS_ENGINE(ibus);
  if (ibus_lookup_table_get_number_of_candidates(engine->data->lookupTable)) {
    ibus_lookup_table_cursor_up(engine->data->lookupTable);
    syncCursorFromTable(engine);
    ibus_engine_update_lookup_table(ibus, engine->data->lookupTable, TRUE);
  }
}

void wetype_ibus_engine_cursor_down(IBusEngine *ibus) {
  auto *engine = WETYPE_IBUS_ENGINE(ibus);
  if (ibus_lookup_table_get_number_of_candidates(engine->data->lookupTable)) {
    ibus_lookup_table_cursor_down(engine->data->lookupTable);
    syncCursorFromTable(engine);
    ibus_engine_update_lookup_table(ibus, engine->data->lookupTable, TRUE);
  }
}

gboolean wetype_ibus_engine_process_key_event(IBusEngine *ibus, guint keyval,
                                              guint keycode, guint state) {
  return processKeyEventInternal(WETYPE_IBUS_ENGINE(ibus), keyval, keycode,
                                 state);
}

void wetype_ibus_engine_finalize(GObject *object) {
  auto *engine = WETYPE_IBUS_ENGINE(object);
  if (engine->data) {
    EngineManager::instance().unregisterEngine(engine->data->session.id);
    delete engine->data;
    engine->data = nullptr;
  }
  G_OBJECT_CLASS(wetype_ibus_engine_parent_class)->finalize(object);
}

} // namespace

static void wetype_ibus_engine_class_init(WeTypeIBusEngineClass *klass) {
  auto *objectClass = G_OBJECT_CLASS(klass);
  objectClass->finalize = wetype_ibus_engine_finalize;

  auto *engineClass = IBUS_ENGINE_CLASS(klass);
  engineClass->enable = wetype_ibus_engine_enable;
  engineClass->disable = wetype_ibus_engine_disable;
  engineClass->focus_in = wetype_ibus_engine_focus_in;
  engineClass->focus_out = wetype_ibus_engine_focus_out;
  engineClass->reset = wetype_ibus_engine_reset;
  engineClass->set_content_type = wetype_ibus_engine_set_content_type;
  engineClass->property_activate = wetype_ibus_engine_property_activate;
  engineClass->candidate_clicked = wetype_ibus_engine_candidate_clicked;
  engineClass->page_up = wetype_ibus_engine_page_up;
  engineClass->page_down = wetype_ibus_engine_page_down;
  engineClass->cursor_up = wetype_ibus_engine_cursor_up;
  engineClass->cursor_down = wetype_ibus_engine_cursor_down;
  engineClass->process_key_event = wetype_ibus_engine_process_key_event;
}

static void wetype_ibus_engine_init(WeTypeIBusEngine *engine) {
  auto &mgr = EngineManager::instance();
  const uint64_t id = mgr.registerEngine(engine);
  engine->data = new EngineData(id);
  engine->data->chinesePunctuation = mgr.settings().chinesePunctuation;
  refreshKeyCaches(engine->data);
  engine->data->lookupTable =
      ibus_lookup_table_new(guint(mgr.settings().pageSize), 0, TRUE, FALSE);
  g_object_ref_sink(engine->data->lookupTable);
  initProperties(engine->data);
}

void wetype_ibus_engine_reopen_if_focused(WeTypeIBusEngine *engine) {
  auto *d = engine->data;
  if (d->focused && d->session.active && !isPasswordBlocked(engine))
    sendBackend(engine, "open");
}

void wetype_ibus_engine_invalidate(WeTypeIBusEngine *engine) {
  auto *d = engine->data;
  d->session.invalidateForRestart();
  d->deferredKeys.clear();
  d->modifierCandidate = fe::KeySpec{};
  if (d->session.active) {
    clearUi(engine);
    if (d->focused && !isPasswordBlocked(engine))
      updatePanel(engine);
  }
}

void wetype_ibus_engine_handle_snapshot(WeTypeIBusEngine *engine,
                                        fe::BackendSnapshot &&snapshot) {
  auto *d = engine->data;
  const bool visible =
      d->session.active && d->focused && !isPasswordBlocked(engine);
  auto result = d->session.applySnapshot(std::move(snapshot), visible);
  if (!result.accepted)
    return;
  EngineManager::instance().backend().markActivity();
  if (!visible)
    return;
  for (const auto &text : result.commits)
    commitString(engine, text);
  if (!result.updateUi)
    return;
  updateCandidates(engine);
  updatePanel(engine);
  auto deferred = std::move(d->deferredKeys);
  d->deferredKeys.clear();
  replayDeferredKeys(engine, std::move(deferred));
}

void wetype_ibus_engine_settings_changed(WeTypeIBusEngine *engine,
                                         bool backendRestarting) {
  auto *d = engine->data;
  d->chinesePunctuation = EngineManager::instance().settings().chinesePunctuation;
  refreshKeyCaches(d);
  if (!backendRestarting && d->focused && d->session.active &&
      !isPasswordBlocked(engine)) {
    updateCandidates(engine);
    updatePanel(engine);
    updateProperties(engine);
  }
}

bool wetype_ibus_engine_timer_tick(WeTypeIBusEngine *engine, uint64_t nowUs,
                                   uint64_t &earliestWake) {
  auto *d = engine->data;
  auto *s = &d->session;
  earliestWake = 0;
  if (s->initialPanelDeadline) {
    if (!s->active || !d->focused || isPasswordBlocked(engine)) {
      s->initialPanelDeadline = 0;
    } else if (nowUs >= s->initialPanelDeadline) {
      updatePanel(engine);
    }
    if (s->initialPanelDeadline)
      earliestWake = s->initialPanelDeadline;
  }
  return s->active && s->seq > s->applied;
}
