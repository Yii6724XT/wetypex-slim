#pragma once
#include "../common/json.hpp"
#include "settings.hpp"
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <sys/types.h>
#include <vector>

namespace wetypex::frontend {

uint64_t monotonicNowUs();

struct BackendRequest {
  uint64_t sessionId = 0;
  uint64_t seq = 0;
  uint64_t epoch = 1;
  std::string op;
  std::string key;
  int index = 0;
  int64_t revision = -1;
  int64_t cursor = -1;
  std::string mapped;
  bool chinesePunctuation = true;
  bool traditional = false;
};

struct BackendSnapshot {
  uint64_t sessionId = 0;
  uint64_t seq = 0;
  uint64_t epoch = 0;
  uint64_t updateId = 0;
  bool pushed = false;
  std::vector<std::string> commits;
  std::string preedit;
  bool hasCursor = false;
  int64_t cursor = 0;
  int64_t editableBegin = 0;
  std::string displayPreedit;
  int64_t displayCursor = 0;
  std::vector<int64_t> cursorStops;
  wire::Json candidates;
  wire::Json cloudFlags;
  uint64_t revision = 0;
};

struct BackendHooks {
  std::function<void(int readFd, int writeFd)> onFdsOpened;
  std::function<void()> onFdsClosed;
  std::function<void(bool wantWrite)> onWriteInterestChanged;
  std::function<void(bool restartNeedsOpen)> onReady;
  std::function<void()> onFailed;
  std::function<void(BackendSnapshot &&)> onSnapshot;
};

class BackendClient {
  BackendHooks hooks_;
  EngineSettings engineSettings_;
  pid_t child_ = -1;
  pid_t syncChild_ = -1;
  int read_ = -1;
  int write_ = -1;
  bool ready_ = false;
  bool failed_ = false;
  uint64_t activity_ = 0;
  uint64_t restartAt_ = 0;
  uint64_t restartBackoff_ = 250000;
  bool restartNeedsOpen_ = false;
  std::string inbound_;
  std::string outbound_;
  std::optional<IdentityStamp> backendIdentity_;

  void flush();
  void receive(const std::string &line);

public:
  explicit BackendClient(BackendHooks hooks);
  ~BackendClient();

  BackendClient(const BackendClient &) = delete;
  BackendClient &operator=(const BackendClient &) = delete;

  void setEngineSettings(const EngineSettings &engine);

  void startSync();
  void stopSync();
  bool start();
  void stop();
  void fail();
  void scheduleRestart();
  void markFailed() { failed_ = true; }
  void markRestartNeedsOpen() { restartNeedsOpen_ = true; }
  void markActivity() { activity_ = monotonicNowUs(); }

  bool send(const BackendRequest &request);
  void onReadable();
  void onWritable();
  void onTimerTick(uint64_t nowUs, bool hasPendingSession);

  bool running() const { return child_ > 0; }
  bool ready() const { return ready_; }
  bool failed() const { return failed_; }
  const std::optional<IdentityStamp> &backendIdentity() const {
    return backendIdentity_;
  }
};

} // namespace wetypex::frontend
