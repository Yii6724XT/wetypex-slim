#include "wetype.hpp"
#include <algorithm>
#include <fcitx-utils/event.h>
#include <fcitx-utils/misc.h>
#include <fcitx/inputpanel.h>
#include <string_view>

namespace wetypex {
using namespace fcitx;

frontend::BackendHooks WeType::makeBackendHooks() {
  frontend::BackendHooks hooks;
  hooks.onFdsOpened = [this](int readFd, int writeFd) {
    attachBackendFds(readFd, writeFd);
  };
  hooks.onFdsClosed = [this]() { detachBackendFds(); };
  hooks.onWriteInterestChanged = [this](bool wantWrite) {
    if (writer_)
      writer_->setEnabled(wantWrite);
  };
  hooks.onReady = [this](bool restartNeedsOpen) {
    if (restartNeedsOpen)
      reopenFocusedSessions();
  };
  hooks.onFailed = [this]() { invalidateSessions(); };
  hooks.onSnapshot = [this](frontend::BackendSnapshot &&snapshot) {
    handleSnapshot(std::move(snapshot));
  };
  return hooks;
}

void WeType::attachBackendFds(int readFd, int writeFd) {
  reader_ = instance_->eventLoop().addIOEvent(
      readFd, IOEventFlag::In, [this](auto *, int, auto) {
        backend_.onReadable();
        return true;
      });
  writer_ = instance_->eventLoop().addIOEvent(
      writeFd, IOEventFlag::Out, [this](auto *, int, auto) {
        backend_.onWritable();
        return true;
      });
  writer_->setEnabled(false);
}

void WeType::detachBackendFds() {
  reader_.reset();
  writer_.reset();
}

void WeType::reopenFocusedSessions() {
  for (auto &[id, ref] : contexts_)
    if (auto *ic = ref.get();
        ic && ic->hasFocus() && ic->propertyFor(&factory_)->active &&
        !passwordBlocked(ic))
      send(ic, "open");
}

void WeType::invalidateSessions() {
  backend_.markRestartNeedsOpen();
  for (auto &[id, ref] : contexts_) {
    if (auto *ic = ref.get()) {
      auto *s = ic->propertyFor(&factory_);
      s->invalidateForRestart();
      s->deferredKeys.clear();
      s->modifierCandidate = Key();
      if (s->active) {
        ic->inputPanel().reset();
        if (ic->hasFocus())
          panel(ic, s);
      }
    }
  }
}

bool WeType::send(InputContext *ic, const char *op, const std::string &key,
                  int index, int64_t revision, int64_t cursor,
                  const std::string &mapped) {
  auto *s = state(ic);
  if (s->beginSend(op))
    s->deferredKeys.clear();
  if (!backend_.running() && !backend_.start()) {
    backend_.markFailed();
    backend_.scheduleRestart();
    panel(ic, s);
    return false;
  }
  const auto request = s->buildRequest(
      op, key, index, revision, cursor, mapped, settings_.chinesePunctuation);
  if (!backend_.send(request))
    return false;
  s->finishSend(op);
  return true;
}

void WeType::replayDeferredKeys(InputContext *ic,
                                std::vector<DeferredKey> keys) {
  auto ref = ic->watch();
  ScopedRestore<bool> restoreReplay(replayingKeys_);
  replayingKeys_ = true;
  for (const auto &item : keys) {
    auto *target = ref.get();
    if (!target || !target->hasFocus() ||
        !target->propertyFor(&factory_)->active || passwordBlocked(target))
      break;
    KeyEvent event(target, item.key, item.release, item.time);
    if (!target->keyEvent(event))
      target->forwardKey(item.key, item.release, item.time);
  }
}

void WeType::handleSnapshot(frontend::BackendSnapshot &&snapshot) {
  auto it = contexts_.find(snapshot.sessionId);
  if (it == contexts_.end())
    return;
  auto *ic = it->second.get();
  if (!ic) {
    contexts_.erase(it);
    return;
  }
  auto *s = state(ic);
  const bool visible = s->active && ic->hasFocus() && !passwordBlocked(ic);
  auto result = s->applySnapshot(std::move(snapshot), visible);
  if (!result.accepted)
    return;
  backend_.markActivity();
  if (!visible)
    return;
  for (const auto &text : result.commits)
    ic->commitString(text);
  if (!result.updateUi)
    return;
  updateCandidates(ic, s);
  panel(ic, s);
  auto deferred = std::move(s->deferredKeys);
  s->deferredKeys.clear();
  replayDeferredKeys(ic, std::move(deferred));
}

bool WeType::handleTimerTick(EventSourceTime *source, uint64_t time) {
  bool pending = false;
  uint64_t panelWake = 0;
  for (auto &[id, ref] : contexts_)
    if (auto *ic = ref.get()) {
      auto *s = ic->propertyFor(&factory_);
      if (s->initialPanelDeadline) {
        if (!s->active || !ic->hasFocus() || passwordBlocked(ic)) {
          s->initialPanelDeadline = 0;
        } else if (time >= s->initialPanelDeadline)
          panel(ic, s);
        if (s->initialPanelDeadline &&
            (!panelWake || s->initialPanelDeadline < panelWake))
          panelWake = s->initialPanelDeadline;
      }
      pending |= s->active && s->seq > s->applied;
    }
  backend_.onTimerTick(time, pending);
  const auto next = time + 100000;
  source->setAccuracy(panelWake ? 1000 : 0);
  source->setTime(panelWake ? std::min(next, panelWake) : next);
  source->setEnabled(true);
  return true;
}

} // namespace wetypex
