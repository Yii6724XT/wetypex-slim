#include "ibus_engine_internal.hpp"
#include "engine_manager.hpp"
#include <string>

namespace fe = wetypex::frontend;
namespace ibus_fe = wetypex::ibus_frontend;
using ibus_fe::EngineManager;

G_DEFINE_TYPE(WeTypeIBusEngine, wetype_ibus_engine, IBUS_TYPE_ENGINE)

namespace {

bool isPasswordPurpose(guint purpose) {
  return purpose == IBUS_INPUT_PURPOSE_PASSWORD ||
         purpose == IBUS_INPUT_PURPOSE_PIN;
}

void wetype_ibus_engine_enable(IBusEngine *ibus) {
  auto *engine = WETYPE_IBUS_ENGINE(ibus);
  auto *d = engine->data;
  auto &mgr = EngineManager::instance();
  mgr.reloadSettingsIfChanged();
  mgr.ensureBackendForActivation();
  d->chinesePunctuation = mgr.settings().chinesePunctuation;
  ibus_fe::refreshKeyCaches(d);
  d->session.english =
      mgr.settings().defaultLanguage == fe::DefaultLanguage::English;
  d->session.languageInitialized = true;
  d->session.active = true;
  ibus_fe::updateProperties(engine, true);
}

void wetype_ibus_engine_disable(IBusEngine *ibus) {
  auto *engine = WETYPE_IBUS_ENGINE(ibus);
  engine->data->session.active = false;
  engine->data->focused = false;
  ibus_fe::resetLocalState(engine, true);
  if (EngineManager::instance().backend().running())
    ibus_fe::sendBackend(engine, "close");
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
  ibus_fe::refreshKeyCaches(d);
  ibus_fe::updateProperties(engine, true);
  if (!ibus_fe::isPasswordBlocked(engine)) {
    ibus_fe::updatePanel(engine);
    ibus_fe::sendBackend(engine, "open");
  }
}

void wetype_ibus_engine_focus_out(IBusEngine *ibus) {
  auto *engine = WETYPE_IBUS_ENGINE(ibus);
  engine->data->focused = false;
  ibus_fe::resetLocalState(engine, true);
}

void wetype_ibus_engine_reset(IBusEngine *ibus) {
  ibus_fe::resetLocalState(WETYPE_IBUS_ENGINE(ibus), true);
}

void wetype_ibus_engine_set_content_type(IBusEngine *ibus, guint purpose,
                                         guint) {
  auto *engine = WETYPE_IBUS_ENGINE(ibus);
  const bool wasBlocked = ibus_fe::isPasswordBlocked(engine);
  engine->data->passwordPurpose = isPasswordPurpose(purpose);
  if (!wasBlocked && ibus_fe::isPasswordBlocked(engine))
    ibus_fe::resetLocalState(engine, true);
}

void wetype_ibus_engine_property_activate(IBusEngine *ibus,
                                          const gchar *propName, guint) {
  auto *engine = WETYPE_IBUS_ENGINE(ibus);
  auto *d = engine->data;
  if (!propName)
    return;
  const std::string name(propName);
  if (name == ibus_fe::kPropMode) {
    ibus_fe::switchLanguage(engine);
  } else if (name == ibus_fe::kPropPunctuation) {
    d->chinesePunctuation = !d->chinesePunctuation;
    ibus_fe::updateProperties(engine);
  } else if (name == ibus_fe::kPropFullWidth) {
    d->session.fullWidth = !d->session.fullWidth;
    ibus_fe::updateProperties(engine);
  } else if (name == ibus_fe::kPropTraditional) {
    d->session.traditional = !d->session.traditional;
    if (EngineManager::instance().backend().running())
      ibus_fe::sendBackend(engine, "reconfigure");
    ibus_fe::updateProperties(engine);
  }
}

void wetype_ibus_engine_candidate_clicked(IBusEngine *ibus, guint index, guint,
                                          guint) {
  auto *engine = WETYPE_IBUS_ENGINE(ibus);
  const int pageSize = EngineManager::instance().settings().pageSize;
  const unsigned globalIndex =
      unsigned(engine->data->session.candidatePage * pageSize) + index;
  ibus_fe::selectCandidate(engine, globalIndex,
                           int64_t(engine->data->session.revision));
}

void wetype_ibus_engine_page_up(IBusEngine *ibus) {
  auto *engine = WETYPE_IBUS_ENGINE(ibus);
  if (ibus_lookup_table_get_number_of_candidates(engine->data->lookupTable)) {
    ibus_lookup_table_page_up(engine->data->lookupTable);
    ibus_fe::syncCursorFromTable(engine);
    ibus_engine_update_lookup_table(ibus, engine->data->lookupTable, TRUE);
  }
}

void wetype_ibus_engine_page_down(IBusEngine *ibus) {
  auto *engine = WETYPE_IBUS_ENGINE(ibus);
  if (ibus_lookup_table_get_number_of_candidates(engine->data->lookupTable)) {
    ibus_lookup_table_page_down(engine->data->lookupTable);
    ibus_fe::syncCursorFromTable(engine);
    ibus_engine_update_lookup_table(ibus, engine->data->lookupTable, TRUE);
  }
}

void wetype_ibus_engine_cursor_up(IBusEngine *ibus) {
  auto *engine = WETYPE_IBUS_ENGINE(ibus);
  if (ibus_lookup_table_get_number_of_candidates(engine->data->lookupTable)) {
    ibus_lookup_table_cursor_up(engine->data->lookupTable);
    ibus_fe::syncCursorFromTable(engine);
    ibus_engine_update_lookup_table(ibus, engine->data->lookupTable, TRUE);
  }
}

void wetype_ibus_engine_cursor_down(IBusEngine *ibus) {
  auto *engine = WETYPE_IBUS_ENGINE(ibus);
  if (ibus_lookup_table_get_number_of_candidates(engine->data->lookupTable)) {
    ibus_lookup_table_cursor_down(engine->data->lookupTable);
    ibus_fe::syncCursorFromTable(engine);
    ibus_engine_update_lookup_table(ibus, engine->data->lookupTable, TRUE);
  }
}

gboolean wetype_ibus_engine_process_key_event(IBusEngine *ibus, guint keyval,
                                              guint keycode, guint state) {
  return ibus_fe::processKeyEvent(WETYPE_IBUS_ENGINE(ibus), keyval, keycode,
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
  engine->data = new ibus_fe::EngineData(id);
  engine->data->chinesePunctuation = mgr.settings().chinesePunctuation;
  ibus_fe::refreshKeyCaches(engine->data);
  engine->data->lookupTable =
      ibus_lookup_table_new(guint(mgr.settings().pageSize), 0, TRUE, FALSE);
  g_object_ref_sink(engine->data->lookupTable);
  ibus_fe::initProperties(engine->data);
}

namespace wetypex::ibus_frontend {

bool sendBackend(WeTypeIBusEngine *engine, const char *op,
                 const std::string &key, int index, int64_t revision,
                 int64_t cursor, const std::string &mapped) {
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
  const auto request = s->buildRequest(op, key, index, revision, cursor, mapped,
                                       d->chinesePunctuation);
  if (!backend.send(request))
    return false;
  s->finishSend(op);
  return true;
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

} // namespace wetypex::ibus_frontend

void wetype_ibus_engine_reopen_if_focused(WeTypeIBusEngine *engine) {
  auto *d = engine->data;
  if (d->focused && d->session.active && !ibus_fe::isPasswordBlocked(engine))
    ibus_fe::sendBackend(engine, "open");
}

void wetype_ibus_engine_invalidate(WeTypeIBusEngine *engine) {
  auto *d = engine->data;
  d->session.invalidateForRestart();
  d->deferredKeys.clear();
  d->modifierCandidate = fe::KeySpec{};
  if (d->session.active) {
    ibus_fe::clearUi(engine);
    if (d->focused && !ibus_fe::isPasswordBlocked(engine))
      ibus_fe::updatePanel(engine);
  }
}

void wetype_ibus_engine_handle_snapshot(WeTypeIBusEngine *engine,
                                        fe::BackendSnapshot &&snapshot) {
  auto *d = engine->data;
  const bool visible =
      d->session.active && d->focused && !ibus_fe::isPasswordBlocked(engine);
  auto result = d->session.applySnapshot(std::move(snapshot), visible);
  if (!result.accepted)
    return;
  EngineManager::instance().backend().markActivity();
  if (!visible)
    return;
  for (const auto &text : result.commits)
    ibus_fe::commitString(engine, text);
  if (!result.updateUi)
    return;
  ibus_fe::updateCandidates(engine);
  ibus_fe::updatePanel(engine);
  auto deferred = std::move(d->deferredKeys);
  d->deferredKeys.clear();
  ibus_fe::replayDeferredKeys(engine, std::move(deferred));
}

void wetype_ibus_engine_settings_changed(WeTypeIBusEngine *engine,
                                         bool backendRestarting) {
  auto *d = engine->data;
  d->chinesePunctuation =
      EngineManager::instance().settings().chinesePunctuation;
  ibus_fe::refreshKeyCaches(d);
  if (!backendRestarting && d->focused && d->session.active &&
      !ibus_fe::isPasswordBlocked(engine)) {
    ibus_fe::updateCandidates(engine);
    ibus_fe::updatePanel(engine);
    ibus_fe::updateProperties(engine);
  }
}

bool wetype_ibus_engine_timer_tick(WeTypeIBusEngine *engine, uint64_t nowUs,
                                   uint64_t &earliestWake) {
  auto *d = engine->data;
  auto *s = &d->session;
  earliestWake = 0;
  if (s->initialPanelDeadline) {
    if (!s->active || !d->focused || ibus_fe::isPasswordBlocked(engine)) {
      s->initialPanelDeadline = 0;
    } else if (nowUs >= s->initialPanelDeadline) {
      ibus_fe::updatePanel(engine);
    }
    if (s->initialPanelDeadline)
      earliestWake = s->initialPanelDeadline;
  }
  return s->active && s->seq > s->applied;
}
