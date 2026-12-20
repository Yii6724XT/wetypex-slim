#pragma once
#include "../frontend/backend_client.hpp"
#include <cstdint>
#include <ibus.h>

G_BEGIN_DECLS

#define WETYPE_TYPE_IBUS_ENGINE (wetype_ibus_engine_get_type())
#define WETYPE_IBUS_ENGINE(obj)                                                \
  (G_TYPE_CHECK_INSTANCE_CAST((obj), WETYPE_TYPE_IBUS_ENGINE,                  \
                              WeTypeIBusEngine))

typedef struct _WeTypeIBusEngine WeTypeIBusEngine;
typedef struct _WeTypeIBusEngineClass WeTypeIBusEngineClass;

struct _WeTypeIBusEngineClass {
  IBusEngineClass parent_class;
};

GType wetype_ibus_engine_get_type(void);

G_END_DECLS

void wetype_ibus_engine_reopen_if_focused(WeTypeIBusEngine *engine);
void wetype_ibus_engine_invalidate(WeTypeIBusEngine *engine);
void wetype_ibus_engine_handle_snapshot(
    WeTypeIBusEngine *engine, wetypex::frontend::BackendSnapshot &&snapshot);
void wetype_ibus_engine_settings_changed(WeTypeIBusEngine *engine,
                                         bool backendRestarting);
bool wetype_ibus_engine_timer_tick(WeTypeIBusEngine *engine, uint64_t nowUs,
                                   uint64_t &earliestWake);
