#define _GNU_SOURCE 1
#include "service.hpp"
#include "service_session.hpp"
#include "host_state.hpp"
#include <algorithm>
#include <cstring>
#include <memory>
#include <tuple>
#include <unistd.h>

namespace {

GroupSyncInfo current_group_sync{true, false, {}, 0, 0, 0, 0};

constexpr size_t kCandidateLimit = 50;

void publish_service_candidates(ServiceSession &s) {
  // A page fetch reads the same immutable revision. Reuse its IDs instead
  // of copying up to 512 candidates again for every window.
  if (s.candidates.empty() ||
      (!s.published.empty() && s.published.back().revision == s.revision))
    return;
  s.published.push_back({s.revision, s.candidates});
  while (s.published.size() > 4)
    s.published.pop_front();
}

void append_pending_scalar(std::string &output, unsigned char value) {
  if (value)
    output.push_back(char(value));
}

void append_utf8_stops(std::vector<size_t> &stops, const std::string &text,
                       size_t begin) {
  size_t offset = 0;
  while (offset < text.size()) {
    const auto first = static_cast<unsigned char>(text[offset]);
    size_t length = first < 0x80 ? 1 : first < 0xe0 ? 2 : first < 0xf0 ? 3 : 4;
    if (offset + length > text.size())
      break;
    offset += length;
    stops.push_back(begin + offset);
  }
}

void read_service_candidates(void *iterator,
                             std::vector<ServiceCandidate> &output) {
  static const auto next = reinterpret_cast<bool (*)(void *, void *)>(
      syms.at("_wxime_candidate_next"));
  output.clear();
  for (size_t rank = 0;
       iterator && rank < kCandidateLimit && output.size() < kCandidateLimit;
       ++rank) {
    alignas(16) unsigned char c[512]{};
    if (!next(iterator, c))
      break;
    const char *text;
    const unsigned char *id;
    uint32_t len, n;
    memcpy(&text, c, 8);
    memcpy(&len, c + 8, 4);
    memcpy(&id, c + 0x20, 8);
    memcpy(&n, c + 0x28, 4);
    if (!text || len > 65536 || n > 65536)
      _exit(89);
    ServiceCandidate candidate;
    candidate.text.assign(text, len);
    candidate.engineText = candidate.text;
    memcpy(&candidate.cover, c + 0x64, 4);
    // Cloud candidates carry a fixed marker pair in the engine's candidate
    // struct; local candidates leave both fields zero.
    uint16_t marker;
    int64_t origin;
    memcpy(&marker, c + 0x44, 2);
    memcpy(&origin, c + 0x58, 8);
    candidate.cloud = marker == 0xfffd && origin == 11000;
    if (id && n)
      candidate.id.assign(id, id + n);
    // Calendar candidates carry their display formats as linked C API info
    // nodes, not in the base word (which remains "日期" or "时间").
    // NewAndCopyCandidateInfoToCStruct: type +0, next +8; TimeFormat (9)
    // stores UTF-8 text +16 and its byte count +24.
    const void *info = nullptr;
    memcpy(&info, c + 0x30, sizeof(info));
    const auto formatBegin = output.size();
    bool expanded = false;
    for (unsigned count = 0; info && count < 128; ++count) {
      const auto *node = static_cast<const unsigned char *>(info);
      uint32_t type = 0, length = 0;
      const char *value = nullptr;
      memcpy(&type, node, sizeof(type));
      if (type == 9 && output.size() < kCandidateLimit - 1) {
        memcpy(&value, node + 16, sizeof(value));
        memcpy(&length, node + 24, sizeof(length));
        if (length > 65536 || (!value && length))
          _exit(89);
        if (length) {
          auto formatted = candidate;
          formatted.calendarFormat = true;
          formatted.text.assign(value, length);
          formatted.engineText = formatted.text;
          output.push_back(std::move(formatted));
          expanded = true;
        }
      }
      memcpy(&info, node + 8, sizeof(info));
    }
    if (expanded) {
      std::rotate(output.begin(), output.begin() + formatBegin, output.end());
    } else {
      output.push_back(std::move(candidate));
    }
  }
  const auto word = std::find_if(
      output.begin(), output.end(),
      [](const auto &candidate) { return !candidate.calendarFormat; });
  if (word != output.end() && word != output.begin())
    std::rotate(output.begin(), word, word + 1);
}

struct CandidateIteratorDeleter {
  void operator()(void *iterator) const {
    static const auto destroy = reinterpret_cast<void (*)(void *)>(
        syms.at("_wxime_delete_candidate_iterator"));
    destroy(iterator);
  }
};
using CandidateIterator = std::unique_ptr<void, CandidateIteratorDeleter>;

bool receive_candidates(ServiceSession &s, const void *payload,
                        bool cloudResult) {
  const auto *bytes = static_cast<const unsigned char *>(payload);
  void *primary = nullptr, *secondary = nullptr;
  uint32_t version;
  memcpy(&primary, bytes, sizeof(primary));
  if (!cloudResult)
    memcpy(&secondary, bytes + 16, sizeof(secondary));
  memcpy(&version, bytes + 24, sizeof(version));
  CandidateIterator extra(secondary != primary ? secondary : nullptr);
  CandidateIterator iterator(primary);
  if (cloudResult && s.nativeCandidateVersion != version)
    return false;
  if (!cloudResult)
    s.nativeCandidateVersion = version;
  read_service_candidates(iterator.get(), s.candidates);
  ++s.revision;
  return true;
}

} // namespace

uint64_t create_service_session(unsigned char (&config)[2048]) {
  memcpy(config + 0xf8, &current_group_sync, sizeof(current_group_sync));
  return ((uint64_t (*)(void *))syms.at("_wxime_create_session"))(config);
}

void configure_group_sync(uint64_t groupId, uint64_t functions,
                          uint64_t phraseVersion, uint64_t dictionaryVersion) {
  current_group_sync = {
      false, false, {}, groupId, functions, phraseVersion, dictionaryVersion};
  ((void (*)(GroupSyncInfo))syms.at("_wxime_group_sync_info_changed"))(
      current_group_sync);
}

bool hotword_collect(void *opaque, HotWord item) {
  auto *array = static_cast<json_object *>(opaque);
  if (json_object_array_length(array) >= 10000)
    return false;
  auto row = wire::object();
  for (auto field : {std::tuple{"id", item.id, item.idlen},
                     std::tuple{"key", item.key, item.keylen},
                     std::tuple{"words", item.words, item.wordslen}}) {
    auto [name, data, size] = field;
    if (size > 65536 || (!data && size))
      _exit(89);
    wire::put(row.get(), name, std::string(data ? data : "", size));
  }
  wire::put(row.get(), "flag", int64_t(item.flag));
  wire::put(row.get(), "kind", int64_t(item.kind));
  json_object_array_add(array, row.release());
  return true;
}

void clear_pending_input(ServiceSession &s) {
  s.pendingRaw.clear();
  s.pendingSelectedSize = 0;
  s.pendingCursor = 0;
  s.displayPreedit.clear();
  s.displayCursor = 0;
  s.cursorStops.clear();
}

void clear_service_candidates(ServiceSession &s) {
  s.nativeCandidateVersion.reset();
  s.published.clear();
  if (!s.candidates.empty()) {
    s.candidates.clear();
    ++s.revision;
  }
}

void clear_service_composition(ServiceSession &s) {
  s.pending = 0;
  s.preedit.clear();
  s.selected.clear();
  s.cursor = 0;
  clear_pending_input(s);
  clear_service_candidates(s);
}

void configure_cloud_session(unsigned char *config, bool cloudCandidates) {
  config[0x41] = cloudCandidates;   // cloud.enable_cloud_search_by_input
  *(uint32_t *)(config + 0x50) = 3; // cloud.process_input.return_cnt
  *(uint32_t *)(config + 0x54) = 1; // cloud.process_input.predict_next_n
}

void service_listener(uint64_t, int32_t *types, void **payloads, uint32_t count,
                      void *opaque) {
  auto &s = *(ServiceSession *)opaque;
  if (count > 64 || (!types && count) || (!payloads && count))
    _exit(89);
  std::lock_guard<std::mutex> guard(s.mutex);
  bool changed = false;
  for (unsigned i = 0; i < count; i++) {
    if (!payloads[i] && types[i] != 5)
      continue;
    if (types[i] == 0 || types[i] == 6) {
      changed |= receive_candidates(s, payloads[i], types[i] == 6);
    } else if (types[i] == 2) {
      const char *text = *(const char **)payloads[i];
      uint32_t n = *(uint32_t *)((char *)payloads[i] + 8);
      if (text && n < 65536) {
        changed = true;
        s.commits.emplace_back(text, n);
        s.selected.clear();
      }
    } else if (types[i] == 5) {
      changed = true;
      void *node = payloads[i];
      unsigned pending = 0;
      std::string raw, display;
      std::vector<size_t> stops{0};
      size_t selectedSize = 0, rawCursor = 0, displayCursor = 0;
      bool hasCursor = false;
      while (node && pending < 4096) {
        ++pending;
        const auto type = *(uint32_t *)node;
        if (type <= 1) {
          const auto length = *(uint32_t *)((char *)node + 24);
          const auto data = *(const char **)((char *)node + 32);
          if (length > 65536 || (!data && length))
            _exit(89);
          std::string value(data ? data : "", length);
          const auto begin = raw.size();
          raw += value;
          display += value;
          if (type == 0) {
            if (begin == selectedSize)
              selectedSize = raw.size();
            append_utf8_stops(stops, value, begin);
          }
        } else if (type == 2 || type == 4 || type == 5) {
          const auto value = *(unsigned char *)((char *)node + 24);
          append_pending_scalar(raw, value);
          append_pending_scalar(display, value);
        } else if (type == 6) {
          if (stops.empty() || stops.back() != raw.size())
            stops.push_back(raw.size());
          display.push_back('\'');
          if (*(unsigned char *)((char *)node + 24) == '\'')
            raw.push_back('\'');
        } else if (type == 7) {
          rawCursor = raw.size();
          displayCursor = display.size();
          hasCursor = true;
        }
        node = *(void **)((char *)node + 8);
      }
      if (node)
        _exit(89);
      s.pending = pending;
      s.pendingRaw = std::move(raw);
      s.pendingSelectedSize = selectedSize;
      s.pendingCursor = hasCursor ? rawCursor : s.pendingRaw.size();
      s.displayPreedit = std::move(display);
      s.displayCursor = hasCursor ? displayCursor : s.displayPreedit.size();
      s.cursorStops = std::move(stops);
    }
  }
  if (changed) {
    ++s.update;
    if (s.transport && std::this_thread::get_id() != s.serviceThread)
      s.transport->notify();
  }
}

void service_drop_last(ServiceSession &s, bool selectedPinyin) {
  ((bool (*)(uint64_t, uint8_t, const void *, uint32_t))syms.at(
      "_wxime_drop_last"))(s.engine, 1, nullptr, 0);
  if (!selectedPinyin)
    return;
  std::lock_guard<std::mutex> lock(s.mutex);
  const auto selected = std::min(s.pendingSelectedSize, s.pendingRaw.size());
  s.selected = s.pendingRaw.substr(0, selected);
  s.preedit = s.pendingRaw.substr(selected);
  s.cursor =
      std::clamp(s.pendingCursor, selected, s.pendingRaw.size()) - selected;
}

bool service_select(ServiceSession &s, unsigned rank, int64_t expected) {
  ServiceCandidate c;
  {
    std::lock_guard<std::mutex> lock(s.mutex);
    const std::vector<ServiceCandidate> *candidates = &s.candidates;
    if (expected >= 0) {
      const auto snapshot = std::find_if(
          s.published.begin(), s.published.end(), [expected](const auto &item) {
            return item.revision == uint64_t(expected);
          });
      if (snapshot == s.published.end())
        return false;
      candidates = &snapshot->candidates;
    }
    if (rank >= candidates->size())
      return false;
    c = (*candidates)[rank];
    s.published.clear();
  }
  using Fn = void (*)(uint64_t, const char *, uint32_t, const void *, uint32_t,
                      const char *, uint32_t, const void *, uint32_t,
                      const void *, uint32_t, const void *);
  ((Fn)syms.at("_wxime_select_candidate"))(
      s.engine, c.engineText.data(), c.engineText.size(), c.id.data(),
      c.id.size(), nullptr, 0, nullptr, 0, nullptr, 0, nullptr);
  {
    std::lock_guard<std::mutex> lock(s.mutex);
    if (c.cover <= s.preedit.size())
      s.preedit.erase(0, c.cover);
    s.cursor = s.preedit.size();
    if (s.pending && s.commits.empty())
      s.selected += c.text;
    if (!s.pending) {
      s.preedit.clear();
      s.selected.clear();
      s.cursor = 0;
      clear_pending_input(s);
    }
  }
  return true;
}

void service_snapshot(ServiceSession &s, json_object *response) {
  if (!s.pending) {
    s.preedit.clear();
    s.selected.clear();
    s.cursor = 0;
    clear_pending_input(s);
  }
  if (s.preedit.empty() && s.selected.empty())
    clear_service_candidates(s);
  publish_service_candidates(s);
  wire::put(response, "revision", int64_t(s.revision));
  wire::put(response, "preedit", s.selected + s.preedit);
  wire::put(response, "cursor", int64_t(s.selected.size() + s.cursor));
  wire::put(response, "editable_begin", int64_t(s.selected.size()));
  if (s.pendingRaw == s.selected + s.preedit) {
    wire::put(response, "display_preedit", s.displayPreedit);
    wire::put(response, "display_cursor", int64_t(s.displayCursor));
    auto *stops = json_object_new_array();
    for (auto stop : s.cursorStops)
      json_object_array_add(stops, json_object_new_int64(stop));
    json_object_object_add(response, "cursor_stops", stops);
  }
  auto *array = json_object_new_array();
  auto *cloud = json_object_new_array();
  const auto count = std::min(s.candidates.size(), kCandidateLimit);
  for (size_t i = 0; i < count; ++i) {
    const auto &candidate = s.candidates[i];
    json_object_array_add(
        array, json_object_new_string_len(candidate.text.data(),
                                          candidate.text.size()));
    json_object_array_add(cloud, json_object_new_boolean(candidate.cloud));
  }
  json_object_object_add(response, "candidates", array);
  json_object_object_add(response, "cloud", cloud);
  array = json_object_new_array();
  // A native operation may emit a selected word and its punctuation
  // separately. They form one insertion for Wayland clients.
  std::string committedText;
  for (auto &c : s.commits)
    committedText += c;
  if (!s.commits.empty())
    json_object_array_add(
        array, json_object_new_string_len(committedText.data(),
                                          committedText.size()));
  json_object_object_add(response, "commits", array);
  wire::put(response, "update_id", int64_t(s.update));
  s.sentUpdate = s.update;
  s.commits.clear();
}
