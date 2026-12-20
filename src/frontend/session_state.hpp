#pragma once
#include "../common/json.hpp"
#include "backend_client.hpp"
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace wetypex::frontend {

struct SnapshotResult {
  bool accepted = false;
  bool updateUi = false;
  std::vector<std::string> commits;
};

struct SessionState {
  uint64_t id = 0;
  uint64_t epoch = 1;
  uint64_t seq = 0;
  uint64_t applied = 0;
  uint64_t revision = 0;
  uint64_t inputSeq = 0;
  uint64_t appliedUpdate = 0;
  uint64_t initialPanelDeadline = 0;
  uint64_t initialPanelInputSeq = 0;
  int candidatePage = 0;
  int candidateCursor = 0;
  wire::Json candidates;
  wire::Json cloudFlags;
  std::string preedit;
  size_t cursor = 0;
  std::string displayPreedit;
  size_t displayCursor = 0;
  size_t editableBegin = 0;
  std::vector<size_t> cursorStops;
  bool doubleQuoteLeft = true;
  bool singleQuoteLeft = true;
  bool english = false;
  bool fullWidth = false;
  bool traditional = false;
  bool languageInitialized = false;
  uint8_t pressedShifts = 0;
  bool selectionPending = false;
  bool active = false;

  explicit SessionState(uint64_t sessionId) : id(sessionId) {}

  void clearDisplay();
  void resetComposition();
  void invalidateForRestart();

  bool beginSend(std::string_view op);
  BackendRequest buildRequest(std::string_view op, const std::string &key,
                              int index, int64_t targetRevision,
                              int64_t targetCursor, const std::string &mapped,
                              bool chinesePunctuation);
  void finishSend(std::string_view op);

  SnapshotResult applySnapshot(BackendSnapshot &&snapshot, bool visible);
  size_t computeCursorTarget(uint32_t navKeysym) const;
  void insertPreeditChar(char ch);
  void erasePreeditBackspace();
  bool erasePreeditDelete();
  std::string resolveSymbol(char ascii, bool chinesePunctuation,
                            bool asciiMode);
};

} // namespace wetypex::frontend
