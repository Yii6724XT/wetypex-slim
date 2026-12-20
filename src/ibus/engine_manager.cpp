#include "engine_manager.hpp"
#include "ibus_engine.hpp"
#include <algorithm>
#include <cerrno>
#include <glib-unix.h>
#include <sys/stat.h>

namespace wetypex::ibus_frontend {

namespace {

EngineManager *gManager = nullptr;

std::optional<FileStamp> statFile(const std::filesystem::path &path) {
  struct stat info{};
  if (stat(path.c_str(), &info) == 0)
    return FileStamp{info.st_dev, info.st_ino, info.st_size,
                     info.st_mtim.tv_sec, info.st_mtim.tv_nsec};
  if (errno == ENOENT)
    return FileStamp{};
  return std::nullopt;
}

} // namespace

EngineManager &EngineManager::instance() {
  if (!gManager)
    gManager = new EngineManager();
  return *gManager;
}

void EngineManager::shutdown() {
  delete gManager;
  gManager = nullptr;
}

EngineManager::EngineManager() : backend_(makeBackendHooks()) {
  auto loaded = frontend::loadSettings();
  settings_ = std::move(loaded.settings);
  rawEngineSettings_ = std::move(loaded.rawEngineSettings);
  configStamp_ = statFile(frontend::configPath());
  backend_.setEngineSettings(settings_.engine);

  timerSource_ = g_timeout_add(100, &EngineManager::handleTimerTick, this);

  const auto cfgPath = frontend::configPath();
  GFile *file = g_file_new_for_path(cfgPath.c_str());
  configMonitor_ =
      g_file_monitor_file(file, G_FILE_MONITOR_NONE, nullptr, nullptr);
  if (configMonitor_) {
    g_signal_connect(configMonitor_, "changed",
                     G_CALLBACK(&EngineManager::handleConfigChanged), this);
  }
  g_object_unref(file);

  if (!backend_.start()) {
    backend_.markFailed();
    backend_.scheduleRestart();
  }
}

EngineManager::~EngineManager() {
  if (configMonitor_) {
    g_file_monitor_cancel(configMonitor_);
    g_object_unref(configMonitor_);
    configMonitor_ = nullptr;
  }
  if (panelWakeSource_) {
    g_source_remove(panelWakeSource_);
    panelWakeSource_ = 0;
  }
  if (timerSource_) {
    g_source_remove(timerSource_);
    timerSource_ = 0;
  }
  backend_.stop();
  backend_.stopSync();
}

frontend::BackendHooks EngineManager::makeBackendHooks() {
  frontend::BackendHooks hooks;
  hooks.onFdsOpened = [this](int readFd, int writeFd) {
    attachFds(readFd, writeFd);
  };
  hooks.onFdsClosed = [this]() { detachFds(); };
  hooks.onWriteInterestChanged = [this](bool wantWrite) {
    setWriteInterest(wantWrite);
  };
  hooks.onReady = [this](bool restartNeedsOpen) { onReady(restartNeedsOpen); };
  hooks.onFailed = [this]() { onFailed(); };
  hooks.onSnapshot = [this](frontend::BackendSnapshot &&snapshot) {
    onSnapshot(std::move(snapshot));
  };
  return hooks;
}

void EngineManager::attachFds(int readFd, int writeFd) {
  readFd_ = readFd;
  writeFd_ = writeFd;
  readSource_ = g_unix_fd_add(
      readFd_, GIOCondition(G_IO_IN | G_IO_HUP | G_IO_ERR),
      &EngineManager::handleReadReady, this);
}

void EngineManager::detachFds() {
  if (readSource_) {
    g_source_remove(readSource_);
    readSource_ = 0;
  }
  if (writeSource_) {
    g_source_remove(writeSource_);
    writeSource_ = 0;
  }
  readFd_ = -1;
  writeFd_ = -1;
}

void EngineManager::setWriteInterest(bool wantWrite) {
  if (wantWrite && writeFd_ >= 0 && !writeSource_) {
    writeSource_ = g_unix_fd_add(
        writeFd_, GIOCondition(G_IO_OUT | G_IO_HUP | G_IO_ERR),
        &EngineManager::handleWriteReady, this);
  } else if (!wantWrite && writeSource_) {
    g_source_remove(writeSource_);
    writeSource_ = 0;
  }
}

gboolean EngineManager::handleReadReady(gint, GIOCondition, gpointer userData) {
  auto *self = static_cast<EngineManager *>(userData);
  self->backend_.onReadable();
  // backend_.onReadable() may have called fail() -> detachFds().
  return self->readSource_ != 0 ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
}

gboolean EngineManager::handleWriteReady(gint, GIOCondition,
                                         gpointer userData) {
  auto *self = static_cast<EngineManager *>(userData);
  self->backend_.onWritable();
  return self->writeSource_ != 0 ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
}

gboolean EngineManager::handleTimerTick(gpointer userData) {
  auto *self = static_cast<EngineManager *>(userData);
  const uint64_t nowUs = frontend::monotonicNowUs();
  bool pending = false;
  uint64_t earliestWake = 0;
  for (auto &[id, engine] : self->engines_) {
    uint64_t wake = 0;
    if (wetype_ibus_engine_timer_tick(engine, nowUs, wake))
      pending = true;
    if (wake && (!earliestWake || wake < earliestWake))
      earliestWake = wake;
  }
  self->backend_.onTimerTick(nowUs, pending);
  if (earliestWake && earliestWake > nowUs) {
    const uint64_t delayMs =
        std::max<uint64_t>(1, (earliestWake - nowUs + 999) / 1000);
    self->schedulePanelWake(delayMs);
  }
  return G_SOURCE_CONTINUE;
}

gboolean EngineManager::handlePanelWake(gpointer userData) {
  auto *self = static_cast<EngineManager *>(userData);
  self->panelWakeSource_ = 0;
  const uint64_t nowUs = frontend::monotonicNowUs();
  uint64_t earliestWake = 0;
  for (auto &[id, engine] : self->engines_) {
    uint64_t wake = 0;
    wetype_ibus_engine_timer_tick(engine, nowUs, wake);
    if (wake && (!earliestWake || wake < earliestWake))
      earliestWake = wake;
  }
  if (earliestWake && earliestWake > nowUs) {
    const uint64_t delayMs =
        std::max<uint64_t>(1, (earliestWake - nowUs + 999) / 1000);
    self->schedulePanelWake(delayMs);
  }
  return G_SOURCE_REMOVE;
}

void EngineManager::schedulePanelWake(uint64_t delayMs) {
  if (panelWakeSource_)
    return;
  panelWakeSource_ = g_timeout_add(guint(std::min<uint64_t>(delayMs, 100)),
                                   &EngineManager::handlePanelWake, this);
}

void EngineManager::handleConfigChanged(GFileMonitor *, GFile *, GFile *,
                                        GFileMonitorEvent eventType,
                                        gpointer userData) {
  if (eventType == G_FILE_MONITOR_EVENT_CHANGED ||
      eventType == G_FILE_MONITOR_EVENT_CREATED ||
      eventType == G_FILE_MONITOR_EVENT_DELETED ||
      eventType == G_FILE_MONITOR_EVENT_RENAMED ||
      eventType == G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT) {
    static_cast<EngineManager *>(userData)->reloadSettingsIfChanged(true);
  }
}

void EngineManager::onReady(bool restartNeedsOpen) {
  if (!restartNeedsOpen)
    return;
  for (auto &[id, engine] : engines_)
    wetype_ibus_engine_reopen_if_focused(engine);
}

void EngineManager::onFailed() {
  backend_.markRestartNeedsOpen();
  for (auto &[id, engine] : engines_)
    wetype_ibus_engine_invalidate(engine);
}

void EngineManager::onSnapshot(frontend::BackendSnapshot &&snapshot) {
  auto it = engines_.find(snapshot.sessionId);
  if (it == engines_.end())
    return;
  wetype_ibus_engine_handle_snapshot(it->second, std::move(snapshot));
}

uint64_t EngineManager::registerEngine(WeTypeIBusEngine *engine) {
  const uint64_t id = ++nextSessionId_;
  engines_[id] = engine;
  return id;
}

void EngineManager::unregisterEngine(uint64_t sessionId) {
  engines_.erase(sessionId);
}

void EngineManager::applyBackendConfig() {
  if (settings_.networkEnabled())
    backend_.startSync();
  else
    backend_.stopSync();
  backend_.stop();
  onFailed();
  if (!backend_.start()) {
    backend_.markFailed();
    backend_.scheduleRestart();
  }
}

void EngineManager::reloadSettingsIfChanged(bool force) {
  const auto newStamp = statFile(frontend::configPath());
  if (!force && newStamp == configStamp_)
    return;
  configStamp_ = newStamp;

  const auto beforeSettings = settings_;
  auto oldEngineSettings = std::move(rawEngineSettings_);
  auto loaded = frontend::loadSettings();
  settings_ = std::move(loaded.settings);
  rawEngineSettings_ = std::move(loaded.rawEngineSettings);
  backend_.setEngineSettings(settings_.engine);

  const bool sameRawEngine =
      (!oldEngineSettings && !rawEngineSettings_) ||
      (oldEngineSettings && rawEngineSettings_ &&
       json_object_equal(oldEngineSettings.get(), rawEngineSettings_.get()));
  const bool identityUnchanged =
      backend_.running() && !backend_.failed() && backend_.backendIdentity() &&
      backend_.backendIdentity() == frontend::identityStamp();
  const bool frontendOnly =
      beforeSettings.engine == settings_.engine && sameRawEngine &&
      identityUnchanged;

  for (auto &[id, engine] : engines_)
    wetype_ibus_engine_settings_changed(engine, !frontendOnly);

  if (!frontendOnly)
    applyBackendConfig();
}

void EngineManager::ensureBackendForActivation() {
  if (settings_.networkEnabled())
    backend_.startSync();
  else
    backend_.stopSync();
}

} // namespace wetypex::ibus_frontend
