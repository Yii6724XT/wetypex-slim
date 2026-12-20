#include "backend_client.hpp"
#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <ctime>
#include <fcntl.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>

extern char **environ;

namespace wetypex::frontend {

uint64_t monotonicNowUs() {
  struct timespec ts{};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return uint64_t(ts.tv_sec) * 1000000ull + uint64_t(ts.tv_nsec) / 1000ull;
}

BackendClient::BackendClient(BackendHooks hooks) : hooks_(std::move(hooks)) {}

BackendClient::~BackendClient() {
  stop();
  stopSync();
}

void BackendClient::setEngineSettings(const EngineSettings &engine) {
  engineSettings_ = engine;
}

void BackendClient::startSync() {
  if (syncChild_ > 0 && waitpid(syncChild_, nullptr, WNOHANG) == 0)
    return;
  syncChild_ = -1;
  const char *override = getenv("WETYPE_SYNCD_LAUNCHER");
  std::string launcher = override && *override ? override : WETYPE_SYNCD;
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null",
                                   O_RDONLY, 0);
  posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null",
                                   O_WRONLY, 0);
  posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null",
                                   O_WRONLY, 0);
  char *argv[] = {launcher.data(), nullptr};
  if (posix_spawn(&syncChild_, launcher.c_str(), &actions, nullptr, argv,
                  environ))
    syncChild_ = -1;
  posix_spawn_file_actions_destroy(&actions);
}

void BackendClient::stopSync() {
  if (syncChild_ <= 0)
    return;
  kill(syncChild_, SIGTERM);
  while (waitpid(syncChild_, nullptr, 0) < 0 && errno == EINTR) {
  }
  syncChild_ = -1;
}

bool BackendClient::start() {
  if (child_ > 0)
    return true;
  int to[2], from[2];
  if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, to) < 0)
    return false;
  if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, from) < 0) {
    close(to[0]);
    close(to[1]);
    return false;
  }
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_adddup2(&actions, to[0], STDIN_FILENO);
  posix_spawn_file_actions_adddup2(&actions, from[1], STDOUT_FILENO);
  posix_spawn_file_actions_addclose(&actions, to[1]);
  posix_spawn_file_actions_addclose(&actions, from[0]);
  const char *override = getenv("WETYPE_BACKEND_LAUNCHER");
  std::string launcher = override ? override : WETYPE_LAUNCHER;
  char *argv[] = {launcher.data(), nullptr};
  const auto identity = identityStamp();
  int result =
      posix_spawn(&child_, launcher.c_str(), &actions, nullptr, argv, environ);
  posix_spawn_file_actions_destroy(&actions);
  close(to[0]);
  close(from[1]);
  if (result) {
    close(to[1]);
    close(from[0]);
    child_ = -1;
    return false;
  }
  backendIdentity_ = identity;
  write_ = to[1];
  read_ = from[0];
  fcntl(write_, F_SETFL, fcntl(write_, F_GETFL) | O_NONBLOCK);
  fcntl(read_, F_SETFL, fcntl(read_, F_GETFL) | O_NONBLOCK);
  failed_ = false;
  restartAt_ = 0;
  activity_ = monotonicNowUs();
  if (hooks_.onFdsOpened)
    hooks_.onFdsOpened(read_, write_);
  return true;
}

void BackendClient::stop() {
  // Detach event loop watchers before closing fds.
  if (hooks_.onFdsClosed)
    hooks_.onFdsClosed();
  if (read_ >= 0)
    close(read_);
  if (write_ >= 0)
    close(write_);
  read_ = write_ = -1;
  if (child_ > 0) {
    kill(child_, SIGKILL);
    while (waitpid(child_, nullptr, 0) < 0 && errno == EINTR) {
    }
    child_ = -1;
  }
  ready_ = false;
  restartAt_ = 0;
  outbound_.clear();
  inbound_.clear();
}

void BackendClient::scheduleRestart() {
  restartAt_ = monotonicNowUs() + restartBackoff_;
  restartBackoff_ = std::min<uint64_t>(restartBackoff_ * 2, 30000000);
}

void BackendClient::fail() {
  stop();
  failed_ = true;
  restartNeedsOpen_ = true;
  scheduleRestart();
  if (hooks_.onFailed)
    hooks_.onFailed();
}

void BackendClient::flush() {
  while (!outbound_.empty() && write_ >= 0) {
    ssize_t n = ::send(write_, outbound_.data(), outbound_.size(), MSG_NOSIGNAL);
    if (n > 0)
      outbound_.erase(0, n);
    else if (n < 0 && errno == EINTR)
      continue;
    else if (n < 0 && errno == EAGAIN)
      break;
    else {
      fail();
      return;
    }
  }
  if (hooks_.onWriteInterestChanged)
    hooks_.onWriteInterestChanged(!outbound_.empty());
}

bool BackendClient::send(const BackendRequest &request) {
  auto json = wire::object();
  wire::put(json.get(), "session", int64_t(request.sessionId));
  wire::put(json.get(), "seq", int64_t(request.seq));
  wire::put(json.get(), "epoch", int64_t(request.epoch));
  wire::put(json.get(), "op", request.op);
  wire::put(json.get(), "candidate_updates", true);
  wire::put(json.get(), "key", request.key);
  wire::put(json.get(), "index", int64_t(request.index));
  wire::put(json.get(), "revision", request.revision);
  wire::put(json.get(), "cursor", request.cursor);
  wire::put(json.get(), "mapped", request.mapped);
  appendEngineConfigFields(json.get(), engineSettings_,
                           request.chinesePunctuation, request.traditional);
  outbound_ += wire::dump(json.get()) + '\n';
  if (outbound_.size() > 262144) {
    fail();
    return false;
  }
  activity_ = monotonicNowUs();
  flush();
  return child_ > 0 && write_ >= 0;
}

void BackendClient::onReadable() {
  if (read_ < 0)
    return;
  char buf[8192];
  for (;;) {
    ssize_t n = read(read_, buf, sizeof(buf));
    if (n > 0) {
      inbound_.append(buf, n);
      if (inbound_.size() > 1048576) {
        fail();
        return;
      }
    } else if (n == 0) {
      fail();
      return;
    } else if (errno == EINTR) {
      continue;
    } else if (errno == EAGAIN) {
      break;
    } else {
      fail();
      return;
    }
  }
  for (;;) {
    auto end = inbound_.find('\n');
    if (end == std::string::npos)
      break;
    auto line = inbound_.substr(0, end);
    inbound_.erase(0, end + 1);
    receive(line);
  }
}

void BackendClient::onWritable() { flush(); }

void BackendClient::receive(const std::string &line) {
  auto j = wire::parse(line);
  if (!j)
    return;
  if (wire::str(j.get(), "event") == "ready") {
    ready_ = true;
    failed_ = false;
    restartBackoff_ = 250000;
    activity_ = monotonicNowUs();
    const bool needsOpen = std::exchange(restartNeedsOpen_, false);
    if (hooks_.onReady)
      hooks_.onReady(needsOpen);
    return;
  }
  if (!hooks_.onSnapshot)
    return;
  BackendSnapshot snapshot;
  snapshot.sessionId = uint64_t(wire::number(j.get(), "session"));
  snapshot.seq = uint64_t(wire::number(j.get(), "seq"));
  snapshot.epoch = uint64_t(wire::number(j.get(), "epoch"));
  snapshot.updateId = uint64_t(wire::number(j.get(), "update_id"));
  snapshot.pushed = wire::str(j.get(), "event") == "update";

  auto *commits = wire::get(j.get(), "commits");
  if (commits && json_object_is_type(commits, json_type_array)) {
    const size_t count = json_object_array_length(commits);
    snapshot.commits.reserve(count);
    for (size_t i = 0; i < count; ++i) {
      auto *v = json_object_array_get_idx(commits, i);
      if (json_object_is_type(v, json_type_string))
        snapshot.commits.emplace_back(json_object_get_string(v));
    }
  }

  snapshot.preedit = wire::str(j.get(), "preedit");
  if (auto *cursorField = wire::get(j.get(), "cursor");
      cursorField && json_object_is_type(cursorField, json_type_int)) {
    snapshot.hasCursor = true;
    snapshot.cursor = json_object_get_int64(cursorField);
  }
  snapshot.editableBegin = wire::number(j.get(), "editable_begin");
  snapshot.displayPreedit = wire::str(j.get(), "display_preedit");
  snapshot.displayCursor = wire::number(j.get(), "display_cursor");

  auto *cursorStops = wire::get(j.get(), "cursor_stops");
  if (cursorStops && json_object_is_type(cursorStops, json_type_array)) {
    const size_t count = json_object_array_length(cursorStops);
    snapshot.cursorStops.reserve(count);
    for (size_t i = 0; i < count; ++i) {
      auto *value = json_object_array_get_idx(cursorStops, i);
      if (json_object_is_type(value, json_type_int))
        snapshot.cursorStops.push_back(json_object_get_int64(value));
    }
  }
  snapshot.candidates.reset(json_object_get(wire::get(j.get(), "candidates")));
  snapshot.cloudFlags.reset(json_object_get(wire::get(j.get(), "cloud")));
  snapshot.revision = uint64_t(wire::number(j.get(), "revision"));
  hooks_.onSnapshot(std::move(snapshot));
}

void BackendClient::onTimerTick(uint64_t nowUs, bool hasPendingSession) {
  if (child_ > 0 && (!ready_ || hasPendingSession) &&
      nowUs >= activity_ + (ready_ ? 30000000 : 180000000))
    fail();
  if (child_ <= 0 && restartAt_ && nowUs >= restartAt_) {
    restartAt_ = 0;
    if (!start())
      scheduleRestart();
  }
}

} // namespace wetypex::frontend
