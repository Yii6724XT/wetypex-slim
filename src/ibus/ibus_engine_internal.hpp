#pragma once
#include "../frontend/key_binding.hpp"
#include "../frontend/session_state.hpp"
#include "ibus_engine.hpp"
#include <cstdint>
#include <string>
#include <vector>

namespace wetypex::ibus_frontend {

struct DeferredIBusKey {
  guint keyval;
  guint keycode;
  guint state;
};

constexpr const char *kPropMode = "InputMode";
constexpr const char *kPropPunctuation = "WeType.Punctuation";
constexpr const char *kPropFullWidth = "WeType.FullWidth";
constexpr const char *kPropTraditional = "WeType.Traditional";

struct EngineData {
  frontend::SessionState session;
  std::vector<frontend::KeySpec> languageSwitchKeys;
  std::vector<frontend::KeySpec> halfFullKeys;
  std::vector<frontend::KeySpec> traditionalSwitchKeys;
  frontend::KeySpec modifierCandidate;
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

} // namespace wetypex::ibus_frontend

struct _WeTypeIBusEngine {
  IBusEngine parent;
  wetypex::ibus_frontend::EngineData *data;
};

namespace wetypex::ibus_frontend {

// Backend / lifecycle helpers (ibus_engine.cpp)
bool sendBackend(WeTypeIBusEngine *engine, const char *op,
                 const std::string &key = "", int index = 0,
                 int64_t revision = -1, int64_t cursor = -1,
                 const std::string &mapped = {});
void resetLocalState(WeTypeIBusEngine *engine, bool sendReset);

// UI / presentation helpers (ibus_ui.cpp)
bool isPasswordBlocked(WeTypeIBusEngine *engine);
void initProperties(EngineData *d);
void updateProperties(WeTypeIBusEngine *engine, bool initial = false);
void clearUi(WeTypeIBusEngine *engine);
void updatePanel(WeTypeIBusEngine *engine);
void updateCandidates(WeTypeIBusEngine *engine);
void syncCursorFromTable(WeTypeIBusEngine *engine);
void moveHorizontalCandidate(WeTypeIBusEngine *engine, bool next);
void commitString(WeTypeIBusEngine *engine, const std::string &text);
bool commitSymbol(WeTypeIBusEngine *engine, char ascii, bool asciiMode);

// Key / selection helpers (ibus_keys.cpp)
void refreshKeyCaches(EngineData *d);
void selectCandidate(WeTypeIBusEngine *engine, unsigned index,
                     int64_t revision = -1);
void switchLanguage(WeTypeIBusEngine *engine);
void replayDeferredKeys(WeTypeIBusEngine *engine,
                        std::vector<DeferredIBusKey> keys);
gboolean processKeyEvent(WeTypeIBusEngine *engine, guint keyval, guint keycode,
                         guint state);

} // namespace wetypex::ibus_frontend
