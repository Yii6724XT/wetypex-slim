#pragma once
#include "../common/json.hpp"
#include "control.hpp"
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

// macOS 2.2.3.657 / Windows 2.1.3.18: the 40-byte aggregate is passed by
// value, and is embedded at session config +0xf8 by mac-capi-v1.
struct GroupSyncInfo {
  bool unknown, debug;
  unsigned char padding[6];
  uint64_t groupId, functions, phraseVersion, dictionaryVersion;
};
static_assert(sizeof(GroupSyncInfo) == 40);
static_assert(offsetof(GroupSyncInfo, groupId) == 8);
static_assert(offsetof(GroupSyncInfo, dictionaryVersion) == 32);

// Verified against +[WXIMEUtil addHotWord:value:] and removeHotWord:.
// The 80-byte aggregate is passed BY VALUE, including in the enumerator
// callback.
struct HotWord {
  const char *id;
  uint32_t idlen, pad0;
  const char *key;
  uint32_t keylen, pad1;
  const char *words;
  uint32_t wordslen, flag;
  const char *file;
  uint32_t filelen, pad2;
  const char *thumb;
  uint32_t thumblen, kind;
};
static_assert(sizeof(HotWord) == 80);

struct ServiceCandidate {
  std::string text, engineText;
  std::vector<unsigned char> id;
  uint32_t cover = 0;
  bool cloud = false, calendarFormat = false;
};

struct ServiceSession {
  uint64_t engine = 0, revision = 0;
  std::optional<uint32_t> nativeCandidateVersion;
  uint64_t sequence = 0, epoch = 0, update = 0, sentUpdate = 0;
  ServiceTransport *transport = nullptr;
  const std::thread::id serviceThread = std::this_thread::get_id();
  bool predicting = false;
  std::string preedit, selected;
  size_t cursor = 0;
  std::string pendingRaw, displayPreedit;
  size_t pendingSelectedSize = 0, pendingCursor = 0;
  size_t displayCursor = 0;
  std::vector<size_t> cursorStops;
  unsigned pending = 0;
  bool preserveCommitSpacing = false;
  bool extendedCandidates = false;
  std::mutex mutex;
  std::vector<ServiceCandidate> candidates;
  struct PublishedCandidates {
    uint64_t revision;
    std::vector<ServiceCandidate> candidates;
  };
  std::deque<PublishedCandidates> published;
  std::vector<std::string> commits;
};

uint64_t create_service_session(unsigned char (&config)[2048]);
bool hotword_collect(void *opaque, HotWord item);
void clear_pending_input(ServiceSession &s);
void clear_service_candidates(ServiceSession &s);
void clear_service_composition(ServiceSession &s);
void configure_cloud_session(unsigned char *config, bool cloudCandidates);
void service_listener(uint64_t, int32_t *types, void **payloads, uint32_t count,
                      void *opaque);
void service_drop_last(ServiceSession &s, bool selectedPinyin);
bool service_select(ServiceSession &s, unsigned rank, int64_t expected = -1);
void service_snapshot(ServiceSession &s, json_object *response,
                      size_t candidateOffset = 0);
