#pragma once
#include "../frontend/backend_client.hpp"
#include "../frontend/settings.hpp"
#include <cstdint>
#include <gio/gio.h>
#include <glib.h>
#include <map>
#include <optional>
#include <string>

typedef struct _WeTypeIBusEngine WeTypeIBusEngine;

namespace wetypex::ibus_frontend {

using FileStamp = std::tuple<dev_t, ino_t, off_t, time_t, long>;

class EngineManager {
  frontend::Settings settings_;
  wire::Json rawEngineSettings_;
  std::optional<FileStamp> configStamp_;
  frontend::BackendClient backend_;
  std::map<uint64_t, WeTypeIBusEngine *> engines_;
  uint64_t nextSessionId_ = 0;

  int readFd_ = -1;
  int writeFd_ = -1;
  guint readSource_ = 0;
  guint writeSource_ = 0;
  guint timerSource_ = 0;
  guint panelWakeSource_ = 0;
  GFileMonitor *configMonitor_ = nullptr;

  frontend::BackendHooks makeBackendHooks();
  void attachFds(int readFd, int writeFd);
  void detachFds();
  void setWriteInterest(bool wantWrite);
  void onReady(bool restartNeedsOpen);
  void onFailed();
  void onSnapshot(frontend::BackendSnapshot &&snapshot);
  void applyBackendConfig();

  static gboolean handleReadReady(gint fd, GIOCondition condition,
                                  gpointer userData);
  static gboolean handleWriteReady(gint fd, GIOCondition condition,
                                   gpointer userData);
  static gboolean handleTimerTick(gpointer userData);
  static gboolean handlePanelWake(gpointer userData);
  static void handleConfigChanged(GFileMonitor *monitor, GFile *file,
                                  GFile *otherFile,
                                  GFileMonitorEvent eventType,
                                  gpointer userData);

  EngineManager();
  ~EngineManager();

public:
  static EngineManager &instance();
  static void shutdown();

  EngineManager(const EngineManager &) = delete;
  EngineManager &operator=(const EngineManager &) = delete;

  uint64_t registerEngine(WeTypeIBusEngine *engine);
  void unregisterEngine(uint64_t sessionId);

  const frontend::Settings &settings() const { return settings_; }
  frontend::BackendClient &backend() { return backend_; }

  void reloadSettingsIfChanged(bool force = false);
  void ensureBackendForActivation();
  void schedulePanelWake(uint64_t delayMs);
};

} // namespace wetypex::ibus_frontend
