#include "settings_store.hpp"
#include "text_helpers.hpp"
#include "wetype.hpp"
#include <algorithm>
#include <fcitx-utils/capabilityflags.h>
#include <fcitx-utils/misc.h>
#include <fcitx/inputpanel.h>
#include <fcitx/statusarea.h>
#include <fcitx/text.h>

namespace wetypex {
using namespace fcitx;

void Word::select(InputContext *ic) const {
  engine_->select(ic, index_, revision_);
}

void WeType::reloadSettings() {
  auto loaded = loadSettingsIntoConfig(config_);
  pageSize_ = loaded.pageSize;
  vertical_ = loaded.vertical;
  chinesePunctuation_ = loaded.chinesePunctuation;
  networkEnabled_ = loaded.networkEnabled;
  engineSettings_ = std::move(loaded.engineSettings);
}

void WeType::saveNativeConfig() {
  saveConfigToFile(config_);
  reloadSettings();
}

bool WeType::frontendOnly(const wetype_config::WeTypeConfig &before) const {
  if (before == config_ || child_ <= 0 || failed_ || !backendIdentity_ ||
      backendIdentity_ != identityStamp())
    return false;
  return isFrontendOnlyConfigChange(before, config_);
}

bool WeType::inlinePreeditEnabled(InputContext *ic) const {
  return *config_.appearance->preeditPosition !=
             wetype_config::PreeditPosition::Candidate &&
         ic->capabilityFlags().test(CapabilityFlag::Preedit) &&
         ic->isPreeditEnabled();
}

void WeType::refreshPresentation() {
  for (auto &[id, ref] : contexts_) {
    if (auto *ic = ref.get(); ic && ic->hasFocus()) {
      auto *s = ic->propertyFor(&factory_);
      if (!s->active || ic->capabilityFlags().test(CapabilityFlag::Password))
        continue;
      updateCandidates(ic, s);
      panel(ic, s);
      ic->updateUserInterface(UserInterfaceComponent::StatusArea);
    }
  }
}

void WeType::panel(InputContext *ic, State *s) {
  if (s->selectionPending && s->seq > s->applied && !failed_) {
    s->initialPanelDeadline = 0;
    return;
  }
  const bool inlinePreedit = inlinePreeditEnabled(ic);
  const bool pendingSpelling =
      !s->preedit.empty() && s->inputSeq > s->applied && !failed_;
  const auto candidates = ic->inputPanel().candidateList();
  const bool keepCandidates =
      pendingSpelling && candidates && candidates->size();
  if (keepCandidates) {
    s->initialPanelDeadline = 0;
    if (inlinePreedit) {
      const bool nativeSpelling = !s->displayPreedit.empty();
      const auto &spelling = nativeSpelling ? s->displayPreedit : s->preedit;
      Text text(spelling);
      text.setCursor(std::min(spelling.size(),
                              nativeSpelling ? s->displayCursor : s->cursor));
      ic->inputPanel().setClientPreedit(text);
      ic->updatePreedit();
    }
    return;
  }
  if (pendingSpelling && !inlinePreedit &&
      s->initialPanelInputSeq != s->inputSeq) {
    const auto time = now(CLOCK_MONOTONIC);
    if (!s->initialPanelDeadline) {
      s->initialPanelDeadline = time + 16000;
      if (timer_) {
        timer_->setAccuracy(1000);
        timer_->setTime(std::min(timer_->time(), s->initialPanelDeadline));
      }
    }
    if (time < s->initialPanelDeadline)
      return;
    s->initialPanelInputSeq = s->inputSeq;
    s->initialPanelDeadline = 0;
  } else {
    s->initialPanelDeadline = 0;
  }
  ic->inputPanel().setAuxUp(Text());
  const std::string displayed =
      !s->displayPreedit.empty() ? s->displayPreedit
      : !pendingSpelling         ? formatPinyinPreedit(s->preedit)
                                 : s->preedit;
  Text text;
  if (!displayed.empty()) {
    text.append(displayed, TextFormatFlag::NoFlag);
    text.setCursor(!s->displayPreedit.empty()
                       ? std::min(s->displayCursor, displayed.size())
                       : displayCursorForRaw(s->preedit, displayed, s->cursor));
  }
  ic->inputPanel().setClientPreedit(inlinePreedit ? text : Text());
  ic->inputPanel().setPreedit(inlinePreedit ? Text() : text);
  Text status;
  if (!displayed.empty() && (failed_ || !ready_))
    status.append(failed_ ? "WeTypeX 核心正在恢复…" : "WeTypeX 核心启动中…");
  ic->inputPanel().setAuxDown(status);
  if (s->preedit.empty())
    ic->inputPanel().setCandidateList(nullptr);
  ic->updatePreedit();
  ic->updateUserInterface(UserInterfaceComponent::InputPanel);
}

void WeType::updateCandidates(InputContext *ic, State *s) {
  auto *candidates = s->candidates.get();
  auto *cloudFlags = s->cloudFlags.get();
  const int count = int(std::min<size_t>(50, candidateArraySize(candidates)));
  auto list = std::make_unique<CommonCandidateList>();
  list->setPageSize(pageSize_);
  list->setCursorPositionAfterPaging(CursorPositionAfterPaging::ResetToFirst);
  list->setSelectionKey(Key::keyListFromString("1 2 3 4 5 6 7 8 9"));
  list->setLayoutHint(vertical_ ? CandidateLayoutHint::Vertical
                                : CandidateLayoutHint::Horizontal);
  if (!s->preedit.empty()) {
    for (int i = 0; i < count; ++i) {
      auto *v = json_object_array_get_idx(candidates, i);
      if (!json_object_is_type(v, json_type_string) ||
          !json_object_get_string_len(v))
        continue;
      std::string display;
      if (candidateArraySize(cloudFlags) > size_t(i) &&
          json_object_get_boolean(json_object_array_get_idx(cloudFlags, i)))
        display += "☁";
      display.append(json_object_get_string(v), json_object_get_string_len(v));
      list->append<Word>(this, std::move(display), unsigned(i), s->revision);
    }
  }
  if (list->totalSize()) {
    s->candidatePage =
        std::clamp(s->candidatePage, 0, std::max(0, list->totalPages() - 1));
    const int pageBegin = s->candidatePage * pageSize_;
    const int pageEnd = std::min(pageBegin + pageSize_, list->totalSize());
    s->candidateCursor = std::clamp(s->candidateCursor, pageBegin,
                                    std::max(pageBegin, pageEnd - 1));
    list->setPage(s->candidatePage);
    list->setGlobalCursorIndex(s->candidateCursor);
    ic->inputPanel().setCandidateList(std::move(list));
  } else {
    ic->inputPanel().setCandidateList(nullptr);
  }
}

void WeType::moveHorizontalCandidate(CommonCandidateList &list,
                                     bool next) const {
  const int pageBegin = list.currentPage() * pageSize_;
  const int pageEnd = std::min(pageBegin + pageSize_, list.totalSize());
  if (next && list.globalCursorIndex() + 1 < pageEnd)
    list.nextCandidate();
  else if (next && list.hasNext())
    list.next();
  else if (!next && list.globalCursorIndex() > pageBegin)
    list.prevCandidate();
  else if (!next && list.hasPrev()) {
    list.prev();
    const int prevEnd =
        std::min((list.currentPage() + 1) * pageSize_, list.totalSize());
    list.setGlobalCursorIndex(std::max(0, prevEnd - 1));
  }
}

std::string WeType::modeDescription(const State *s) const {
  return std::string(s->english
                         ? (s->capsLock ? "英文 · 大写锁定" : "英文")
                         : (s->traditional ? "中文 · 繁体" : "中文 · 简体")) +
         (s->fullWidth ? " · 全角" : " · 半角") +
         (s->english || (!s->fullWidth && !chinesePunctuation_)
              ? " · 英文标点"
              : " · 中文标点");
}

void WeType::modeChanged(InputContext *ic, State *s, bool notify) {
  ic->updateUserInterface(UserInterfaceComponent::StatusArea);
  if (notify && s->active && ic->hasFocus() &&
      !ic->capabilityFlags().test(CapabilityFlag::Password))
    instance_->showCustomInputMethodInformation(ic, modeDescription(s));
}

std::string WeType::subMode(const InputMethodEntry &, InputContext &ic) {
  return modeDescription(state(&ic));
}

std::string WeType::subModeIconImpl(const InputMethodEntry &,
                                    InputContext &ic) {
  const auto *s = state(&ic);
  return s->english ? (s->capsLock ? "fcitx5-wetypex-en-caps"
                                   : "fcitx5-wetypex-en")
                    : s->traditional ? "fcitx5-wetypex-traditional"
                                     : "fcitx5-wetypex-zh";
}

std::string WeType::subModeLabelImpl(const InputMethodEntry &,
                                     InputContext &ic) {
  const auto *s = state(&ic);
  return s->english ? (s->capsLock ? "A" : "a")
                    : s->traditional ? "繁" : "中";
}

void WeType::setConfig(const RawConfig &raw) {
  const auto before = config_;
  config_.load(raw, true);
  saveNativeConfig();
  if (frontendOnly(before)) {
    refreshPresentation();
    return;
  }
  if (networkEnabled_) {
    applyDeviceFunctions();
    startSync();
  } else {
    stopSync();
  }
  stop();
  invalidateSessions();
  if (!start()) {
    failed_ = true;
    scheduleRestart();
  }
}

void WeType::setConfigForInputMethod(const InputMethodEntry &,
                                     const RawConfig &raw) {
  setConfig(raw);
}

void WeType::reloadConfig() {
  const auto before = config_;
  auto oldEngineSettings = std::move(engineSettings_);
  reloadSettings();
  if (frontendOnly(before) && oldEngineSettings && engineSettings_ &&
      json_object_equal(oldEngineSettings.get(), engineSettings_.get())) {
    refreshPresentation();
    return;
  }
  if (networkEnabled_)
    startSync();
  else
    stopSync();
  stop();
  invalidateSessions();
  if (!start()) {
    failed_ = true;
    scheduleRestart();
  }
}

} // namespace wetypex
