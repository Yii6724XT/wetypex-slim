#pragma once
#include "../frontend/session_state.hpp"
#include <fcitx-utils/key.h>
#include <fcitx/inputcontext.h>
#include <fcitx/inputcontextproperty.h>
#include <vector>

namespace wetypex {

struct DeferredKey {
  fcitx::Key key;
  bool release;
  int time;
};

struct State : fcitx::InputContextProperty, frontend::SessionState {
  std::vector<DeferredKey> deferredKeys;
  fcitx::Key modifierCandidate;
  fcitx::TrackableObjectReference<fcitx::InputContext> ic;
  State(uint64_t n, fcitx::InputContext &context)
      : frontend::SessionState(n), ic(context.watch()) {}
};

template <typename T> struct ScopedRestore {
  T &value;
  T previous;
  explicit ScopedRestore(T &target) : value(target), previous(target) {}
  ScopedRestore(const ScopedRestore &) = delete;
  ScopedRestore &operator=(const ScopedRestore &) = delete;
  ~ScopedRestore() { value = previous; }
};

} // namespace wetypex
