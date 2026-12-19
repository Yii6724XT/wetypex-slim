#pragma once
#include "../common/json.hpp"
#include <cstddef>
#include <cstdint>
#include <fcitx-utils/key.h>
#include <fcitx/inputcontext.h>
#include <fcitx/inputcontextproperty.h>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace wetypex {

struct DeferredKey {
  fcitx::Key key;
  bool release;
  int time;
};

struct State : fcitx::InputContextProperty {
  uint64_t id, epoch = 1, seq = 0, applied = 0, revision = 0, inputSeq = 0;
  uint64_t appliedUpdate = 0;
  uint64_t initialPanelDeadline = 0;
  uint64_t initialPanelInputSeq = 0;
  uint64_t cloudPollUntil = 0, lastCloudPoll = 0;
  int candidatePage = 0, candidateCursor = 0;
  wire::Json candidates, cloudFlags;
  std::string preedit;
  size_t cursor = 0;
  std::string displayPreedit;
  size_t displayCursor = 0, editableBegin = 0;
  std::vector<size_t> cursorStops;
  bool doubleQuoteLeft = true, singleQuoteLeft = true;
  bool english = false, fullWidth = false, traditional = false;
  bool languageInitialized = false;
  bool capsLock = false, capsLockFromDisplay = false;
  uint8_t pressedShifts = 0;
  bool selectionPending = false;
  std::vector<DeferredKey> deferredKeys;
  bool active = false;
  fcitx::Key modifierCandidate;
  fcitx::TrackableObjectReference<fcitx::InputContext> ic;
  State(uint64_t n, fcitx::InputContext &context) : id(n), ic(context.watch()) {}
};

inline void clearDisplayState(State *state) {
  state->candidates.reset();
  state->cloudFlags.reset();
  state->displayPreedit.clear();
  state->displayCursor = 0;
  state->editableBegin = 0;
  state->cursorStops.clear();
}

inline bool lockedCaps(
    const std::optional<std::tuple<uint32_t, uint32_t, uint32_t>> &mask) {
  return mask && (std::get<2>(*mask) & uint32_t(fcitx::KeyState::CapsLock));
}

template <typename T> struct ScopedRestore {
  T &value;
  T previous;
  explicit ScopedRestore(T &target) : value(target), previous(target) {}
  ScopedRestore(const ScopedRestore &) = delete;
  ScopedRestore &operator=(const ScopedRestore &) = delete;
  ~ScopedRestore() { value = previous; }
};

} // namespace wetypex
