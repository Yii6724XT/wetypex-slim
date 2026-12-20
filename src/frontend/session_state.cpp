#include "session_state.hpp"
#include "punctuation.hpp"
#include <algorithm>

namespace wetypex::frontend {

void SessionState::clearDisplay() {
  candidates.reset();
  cloudFlags.reset();
  displayPreedit.clear();
  displayCursor = 0;
  editableBegin = 0;
  cursorStops.clear();
}

void SessionState::resetComposition() {
  preedit.clear();
  cursor = 0;
  clearDisplay();
}

void SessionState::invalidateForRestart() {
  pressedShifts = 0;
  ++epoch;
  seq = applied = inputSeq = 0;
  initialPanelInputSeq = 0;
  appliedUpdate = 0;
  initialPanelDeadline = 0;
  selectionPending = false;
  resetComposition();
}

bool SessionState::beginSend(std::string_view op) {
  if (op != "poll")
    candidatePage = candidateCursor = 0;
  if (op != "select" && op != "poll") {
    selectionPending = false;
    return true; // Caller should clear framework-specific deferredKeys.
  }
  return false;
}

BackendRequest SessionState::buildRequest(std::string_view op,
                                          const std::string &key, int index,
                                          int64_t targetRevision,
                                          int64_t targetCursor,
                                          const std::string &mapped,
                                          bool chinesePunctuation) {
  ++seq;
  if (op == "key" || op == "backspace" || op == "delete" || op == "move" ||
      op == "reconfigure")
    inputSeq = seq;
  return BackendRequest{id,
                        seq,
                        epoch,
                        std::string(op),
                        key,
                        index,
                        targetRevision,
                        targetCursor,
                        mapped,
                        chinesePunctuation,
                        traditional};
}

void SessionState::finishSend(std::string_view op) {
  if (op == "select" || op == "punctuation" || op == "raw" ||
      op == "reconfigure")
    selectionPending = true;
}

SnapshotResult SessionState::applySnapshot(BackendSnapshot &&snapshot,
                                           bool visible) {
  SnapshotResult result;
  if (snapshot.epoch != epoch || snapshot.seq < applied || snapshot.seq > seq ||
      (snapshot.seq == applied &&
       (!snapshot.pushed || snapshot.updateId <= appliedUpdate)))
    return result;
  applied = snapshot.seq;
  appliedUpdate = snapshot.updateId;
  result.accepted = true;
  if (!visible)
    return result;

  result.commits = std::move(snapshot.commits);
  if (snapshot.seq != seq)
    return result;

  selectionPending = false;
  preedit = std::move(snapshot.preedit);
  cursor = snapshot.hasCursor
               ? std::min<size_t>(std::max<int64_t>(0, snapshot.cursor),
                                  preedit.size())
               : preedit.size();
  editableBegin = std::min<size_t>(
      std::max<int64_t>(0, snapshot.editableBegin), preedit.size());
  displayPreedit = std::move(snapshot.displayPreedit);
  displayCursor = std::min<size_t>(
      std::max<int64_t>(0, snapshot.displayCursor), displayPreedit.size());
  cursorStops.clear();
  for (const auto stop : snapshot.cursorStops) {
    if (stop >= 0 && size_t(stop) <= preedit.size() &&
        (cursorStops.empty() || size_t(stop) > cursorStops.back()))
      cursorStops.push_back(size_t(stop));
  }
  candidates = std::move(snapshot.candidates);
  cloudFlags = std::move(snapshot.cloudFlags);
  revision = snapshot.revision;
  result.updateUi = true;
  return result;
}

size_t SessionState::computeCursorTarget(uint32_t navKeysym) const {
  // Standard X11 KeySyms: Home=0xff50, Left=0xff51, Right=0xff53, End=0xff57.
  size_t target = cursor;
  if (navKeysym == 0xff50) {
    target = editableBegin;
  } else if (navKeysym == 0xff57) {
    target = preedit.size();
  } else if (navKeysym == 0xff51 && target) {
    size_t previous = editableBegin;
    for (const auto stop : cursorStops) {
      if (stop >= target)
        break;
      if (stop >= editableBegin)
        previous = stop;
    }
    if (cursorStops.empty() && target > editableBegin)
      previous = previousUtf8Offset(preedit, target, editableBegin);
    target = previous;
  } else if (navKeysym == 0xff53 && target < preedit.size()) {
    const auto next =
        std::upper_bound(cursorStops.begin(), cursorStops.end(), target);
    target = next != cursorStops.end()
                 ? *next
                 : target +
                       firstUtf8Size(std::string_view(preedit).substr(target));
  }
  return std::min(target, preedit.size());
}

void SessionState::insertPreeditChar(char ch) {
  cursor = std::min(cursor, preedit.size());
  preedit.insert(cursor, 1, ch);
  ++cursor;
  clearDisplay();
}

void SessionState::erasePreeditBackspace() {
  cursor = std::min(cursor, preedit.size());
  if (cursor) {
    const size_t pos = previousUtf8Offset(preedit, cursor);
    preedit.erase(pos, cursor - pos);
    cursor = pos;
    clearDisplay();
  }
}

bool SessionState::erasePreeditDelete() {
  cursor = std::min(cursor, preedit.size());
  if (cursor >= preedit.size())
    return false;
  const auto count = firstUtf8Size(std::string_view(preedit).substr(cursor));
  preedit.erase(cursor, count);
  clearDisplay();
  return true;
}

std::string SessionState::resolveSymbol(char ascii, bool chinesePunctuation,
                                        bool asciiMode) {
  return resolvePunctuation(ascii, fullWidth, chinesePunctuation, asciiMode,
                            doubleQuoteLeft, singleQuoteLeft);
}

} // namespace wetypex::frontend
