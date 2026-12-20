#include "../frontend/punctuation.hpp"
#include "engine_manager.hpp"
#include "ibus_engine_internal.hpp"
#include <algorithm>
#include <string>

namespace fe = wetypex::frontend;

namespace wetypex::ibus_frontend {

namespace {

guint utf8CharIndex(const std::string &text, size_t byteOffset) {
  const size_t clamped = std::min(byteOffset, text.size());
  return guint(g_utf8_strlen(text.c_str(), gssize(clamped)));
}

IBusText *makeText(const std::string &text) {
  return ibus_text_new_from_string(text.c_str());
}

bool inlinePreeditEnabled(WeTypeIBusEngine *engine) {
  const auto &settings = EngineManager::instance().settings();
  return settings.preeditPosition != fe::PreeditPosition::Candidate &&
         (IBUS_ENGINE(engine)->client_capabilities & IBUS_CAP_PREEDIT_TEXT);
}

} // namespace

bool isPasswordBlocked(WeTypeIBusEngine *engine) {
  return EngineManager::instance().settings().passwordProtection &&
         engine->data->passwordPurpose;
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

void updateProperties(WeTypeIBusEngine *engine, bool initial) {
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
  if (pendingSpelling && existingCandidates > 0) {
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
  const int pageSize =
      std::max(1, EngineManager::instance().settings().pageSize);
  const int pos = int(ibus_lookup_table_get_cursor_pos(d->lookupTable));
  s->candidateCursor = pos;
  s->candidatePage = pos / pageSize;
}

void moveHorizontalCandidate(WeTypeIBusEngine *engine, bool next) {
  auto *d = engine->data;
  auto *table = d->lookupTable;
  const int total = int(ibus_lookup_table_get_number_of_candidates(table));
  if (total <= 0)
    return;
  const int pageSize =
      std::max(1, EngineManager::instance().settings().pageSize);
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

} // namespace wetypex::ibus_frontend
