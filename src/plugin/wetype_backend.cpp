#include "wetype.hpp"
#include "settings_store.hpp"
#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <fcitx-utils/capabilityflags.h>
#include <fcitx-utils/event.h>
#include <fcitx-utils/misc.h>
#include <fcitx/inputpanel.h>
#include <fcntl.h>
#include <fstream>
#include <iterator>
#include <spawn.h>
#include <string_view>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

namespace wetypex {
using namespace fcitx;

void WeType::startProcess(const std::vector<std::string> &args) {
  if (args.empty())
    return;
  std::vector<char *> argv;
  argv.reserve(args.size() + 1);
  for (const auto &arg : args)
    argv.push_back(const_cast<char *>(arg.c_str()));
  argv.push_back(nullptr);
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null",
                                   O_RDONLY, 0);
  posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null",
                                   O_WRONLY, 0);
  posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null",
                                   O_WRONLY, 0);
  pid_t pid = -1;
  if (posix_spawn(&pid, argv[0], &actions, nullptr, argv.data(), environ) ==
          0 &&
      pid > 0)
    helperPids_.push_back(pid);
  posix_spawn_file_actions_destroy(&actions);
}

void WeType::reapHelpers() {
  for (auto it = helperPids_.begin(); it != helperPids_.end();) {
    if (waitpid(*it, nullptr, WNOHANG) == *it || errno == ECHILD)
      it = helperPids_.erase(it);
    else
      ++it;
  }
}

void WeType::startSync() {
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

void WeType::stopSync() {
  if (syncChild_ <= 0)
    return;
  kill(syncChild_, SIGTERM);
  while (waitpid(syncChild_, nullptr, 0) < 0 && errno == EINTR) {
  }
  syncChild_ = -1;
}

void WeType::applyDeviceFunctions() {
  std::ifstream input(stateDirectory() / "sync-state.json");
  std::string bytes((std::istreambuf_iterator<char>(input)), {});
  auto st = wire::parse(bytes);
  auto group = wire::number(st.get(), "group_id");
  if (group <= 0)
    return;
  const auto &devices = *config_.devices;
  uint64_t mask =
      (uint64_t(wire::number(st.get(), "func_switch")) & ~uint64_t(7)) |
      (*devices.clipboardSync ? 1 : 0) | (*devices.phraseSync ? 2 : 0) |
      (*devices.dictionarySync ? 4 : 0);
  startProcess({WETYPE_ACCOUNT_TOOL, "set-functions", std::to_string(group),
                std::to_string(mask)});
}

void WeType::stop() {
  reader_.reset();
  writer_.reset();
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
  backendUpdates_ = false;
  restartAt_ = 0;
  outbound_.clear();
  inbound_.clear();
}

void WeType::scheduleRestart() {
  restartAt_ = now(CLOCK_MONOTONIC) + restartBackoff_;
  restartBackoff_ = std::min<uint64_t>(restartBackoff_ * 2, 30000000);
}

void WeType::fail() {
  stop();
  failed_ = true;
  restartNeedsOpen_ = true;
  scheduleRestart();
  invalidateSessions();
}

void WeType::invalidateSessions() {
  restartNeedsOpen_ = true;
  for (auto &[id, ref] : contexts_) {
    if (auto *ic = ref.get()) {
      auto *s = ic->propertyFor(&factory_);
      s->pressedShifts = 0;
      ++s->epoch;
      s->seq = s->applied = s->inputSeq = 0;
      s->initialPanelInputSeq = 0;
      s->appliedUpdate = 0;
      s->initialPanelDeadline = 0;
      s->selectionPending = false;
      s->deferredKeys.clear();
      s->modifierCandidate = Key();
      s->preedit.clear();
      s->cursor = 0;
      clearDisplayState(s);
      s->cloudPollUntil = 0;
      if (s->active) {
        ic->inputPanel().reset();
        if (ic->hasFocus())
          panel(ic, s);
      }
    }
  }
}

bool WeType::start() {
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
  activity_ = now(CLOCK_MONOTONIC);
  reader_ = instance_->eventLoop().addIOEvent(
      read_, IOEventFlag::In, [this](auto *, int fd, auto) {
        char buf[8192];
        for (;;) {
          ssize_t n = read(fd, buf, sizeof(buf));
          if (n > 0) {
            inbound_.append(buf, n);
            if (inbound_.size() > 1048576) {
              fail();
              return true;
            }
          } else if (n == 0) {
            fail();
            return true;
          } else if (errno == EINTR) {
            continue;
          } else if (errno == EAGAIN) {
            break;
          } else {
            fail();
            return true;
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
        return true;
      });
  writer_ = instance_->eventLoop().addIOEvent(
      write_, IOEventFlag::Out, [this](auto *, int, auto) {
        flush();
        return true;
      });
  writer_->setEnabled(false);
  return true;
}

void WeType::flush() {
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
  if (writer_)
    writer_->setEnabled(!outbound_.empty());
}

bool WeType::send(InputContext *ic, const char *op, const std::string &key,
                  int index, int64_t revision, int64_t cursor,
                  const std::string &mapped) {
  auto *s = state(ic);
  if (std::string_view(op) != "poll")
    s->candidatePage = s->candidateCursor = 0;
  if (std::string_view(op) != "select" && std::string_view(op) != "poll") {
    s->selectionPending = false;
    s->deferredKeys.clear();
  }
  if (child_ <= 0 && !start()) {
    failed_ = true;
    scheduleRestart();
    panel(ic, s);
    return false;
  }
  auto json = wire::object();
  wire::put(json.get(), "session", int64_t(s->id));
  wire::put(json.get(), "seq", int64_t(++s->seq));
  if (std::string_view(op) == "key" || std::string_view(op) == "backspace" ||
      std::string_view(op) == "delete" || std::string_view(op) == "move" ||
      std::string_view(op) == "reconfigure")
    s->inputSeq = s->seq;
  wire::put(json.get(), "epoch", int64_t(s->epoch));
  wire::put(json.get(), "op", std::string(op));
  wire::put(json.get(), "candidate_updates", true);
  wire::put(json.get(), "key", key);
  wire::put(json.get(), "index", int64_t(index));
  wire::put(json.get(), "revision", revision);
  wire::put(json.get(), "cursor", cursor);
  wire::put(json.get(), "mapped", mapped);
  wire::put(json.get(), "pair_cursor", int64_t(-1));
  appendEngineConfigFields(json.get(), config_, chinesePunctuation_,
                           s->traditional);
  outbound_ += wire::dump(json.get()) + '\n';
  if (outbound_.size() > 262144) {
    fail();
    return false;
  }
  const std::string_view operation(op);
  if (operation == "select" || operation == "punctuation" ||
      operation == "raw" || operation == "reconfigure")
    s->selectionPending = true;
  activity_ = now(CLOCK_MONOTONIC);
  flush();
  return child_ > 0 && write_ >= 0;
}

void WeType::replayDeferredKeys(InputContext *ic,
                                std::vector<DeferredKey> keys) {
  auto ref = ic->watch();
  ScopedRestore<bool> restoreReplay(replayingKeys_);
  replayingKeys_ = true;
  for (const auto &item : keys) {
    auto *target = ref.get();
    if (!target || !target->hasFocus() ||
        !target->propertyFor(&factory_)->active ||
        target->capabilityFlags().test(CapabilityFlag::Password))
      break;
    KeyEvent event(target, item.key, item.release, item.time);
    if (!target->keyEvent(event))
      target->forwardKey(item.key, item.release, item.time);
  }
}

void WeType::receive(const std::string &line) {
  auto j = wire::parse(line);
  if (!j)
    return;
  if (wire::str(j.get(), "event") == "ready") {
    ready_ = true;
    backendUpdates_ = wire::number(j.get(), "candidate_updates", 0);
    failed_ = false;
    restartBackoff_ = 250000;
    activity_ = now(CLOCK_MONOTONIC);
    if (restartNeedsOpen_) {
      restartNeedsOpen_ = false;
      for (auto &[id, ref] : contexts_)
        if (auto *ic = ref.get();
            ic && ic->hasFocus() && ic->propertyFor(&factory_)->active &&
            !ic->capabilityFlags().test(CapabilityFlag::Password))
          send(ic, "open");
    }
    return;
  }
  auto id = wire::number(j.get(), "session");
  auto it = contexts_.find(id);
  if (it == contexts_.end())
    return;
  auto *ic = it->second.get();
  if (!ic) {
    contexts_.erase(it);
    return;
  }
  auto *s = state(ic);
  auto seq = uint64_t(wire::number(j.get(), "seq"));
  auto respEpoch = uint64_t(wire::number(j.get(), "epoch"));
  const auto update = uint64_t(wire::number(j.get(), "update_id"));
  const bool pushed = wire::str(j.get(), "event") == "update";
  if (respEpoch != s->epoch || seq < s->applied || seq > s->seq ||
      (seq == s->applied && (!pushed || update <= s->appliedUpdate)))
    return;
  s->applied = seq;
  s->appliedUpdate = update;
  activity_ = now(CLOCK_MONOTONIC);
  if (!s->active || !ic->hasFocus() ||
      ic->capabilityFlags().test(CapabilityFlag::Password))
    return;

  auto *commits = wire::get(j.get(), "commits");
  if (commits && json_object_is_type(commits, json_type_array))
    for (size_t i = 0; i < json_object_array_length(commits); ++i) {
      auto *v = json_object_array_get_idx(commits, i);
      if (json_object_is_type(v, json_type_string))
        ic->commitString(json_object_get_string(v));
    }
  if (seq != s->seq)
    return;
  s->selectionPending = false;
  s->preedit = wire::str(j.get(), "preedit");
  s->cursor = std::min<size_t>(
      std::max<int64_t>(0, wire::number(j.get(), "cursor", s->preedit.size())),
      s->preedit.size());
  s->editableBegin = std::min<size_t>(
      std::max<int64_t>(0, wire::number(j.get(), "editable_begin")),
      s->preedit.size());
  s->displayPreedit = wire::str(j.get(), "display_preedit");
  s->displayCursor = std::min<size_t>(
      std::max<int64_t>(0, wire::number(j.get(), "display_cursor")),
      s->displayPreedit.size());
  s->cursorStops.clear();
  auto *cursorStops = wire::get(j.get(), "cursor_stops");
  if (cursorStops && json_object_is_type(cursorStops, json_type_array))
    for (size_t i = 0; i < json_object_array_length(cursorStops); ++i) {
      auto *value = json_object_array_get_idx(cursorStops, i);
      if (json_object_is_type(value, json_type_int)) {
        const auto stop = json_object_get_int64(value);
        if (stop >= 0 && size_t(stop) <= s->preedit.size() &&
            (s->cursorStops.empty() || size_t(stop) > s->cursorStops.back()))
          s->cursorStops.push_back(size_t(stop));
      }
    }
  s->candidates.reset(json_object_get(wire::get(j.get(), "candidates")));
  s->cloudFlags.reset(json_object_get(wire::get(j.get(), "cloud")));
  s->revision = uint64_t(wire::number(j.get(), "revision"));
  updateCandidates(ic, s);
  panel(ic, s);
  auto deferred = std::move(s->deferredKeys);
  s->deferredKeys.clear();
  replayDeferredKeys(ic, std::move(deferred));
}

bool WeType::handleTimerTick(EventSourceTime *source, uint64_t time) {
  reapHelpers();
  bool pending = false;
  uint64_t panelWake = 0;
  for (auto &[id, ref] : contexts_)
    if (auto *ic = ref.get()) {
      auto *s = ic->propertyFor(&factory_);
      if (s->initialPanelDeadline) {
        if (!s->active || !ic->hasFocus() ||
            ic->capabilityFlags().test(CapabilityFlag::Password)) {
          s->initialPanelDeadline = 0;
        } else if (time >= s->initialPanelDeadline)
          panel(ic, s);
        if (s->initialPanelDeadline &&
            (!panelWake || s->initialPanelDeadline < panelWake))
          panelWake = s->initialPanelDeadline;
      }
      pending |= s->active && s->seq > s->applied;
      if (networkEnabled_ && *config_.input->cloudCandidates &&
          !backendUpdates_ && ready_ && s->active && ic->hasFocus() &&
          !s->preedit.empty() && s->seq == s->applied &&
          time < s->cloudPollUntil && time >= s->lastCloudPoll + 100000) {
        s->lastCloudPoll = time;
        send(ic, "poll");
      }
    }
  if (child_ > 0 && (!ready_ || pending) &&
      time >= activity_ + (ready_ ? 30000000 : 180000000))
    fail();
  if (child_ <= 0 && restartAt_ && time >= restartAt_) {
    restartAt_ = 0;
    if (!start())
      scheduleRestart();
  }
  const auto next = time + 100000;
  source->setAccuracy(panelWake ? 1000 : 0);
  source->setTime(panelWake ? std::min(next, panelWake) : next);
  source->setEnabled(true);
  return true;
}

} // namespace wetypex
