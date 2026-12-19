#define _GNU_SOURCE 1
#include "host_state.hpp"
#include "service.hpp"
#include "service_session.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <string>
#include <unistd.h>

namespace {

using SessionMap = std::map<uint64_t, std::unique_ptr<ServiceSession>>;

void push_async_updates(SessionMap &sessions, ServiceTransport &transport) {
  for (auto &[client, state] : sessions) {
    auto &s = *state;
    std::lock_guard<std::mutex> lock(s.mutex);
    if (!s.transport || !s.sequence || s.update == s.sentUpdate)
      continue;
    auto response = wire::object();
    wire::put(response.get(), "event", std::string("update"));
    wire::put(response.get(), "session", int64_t(client));
    wire::put(response.get(), "seq", int64_t(s.sequence));
    wire::put(response.get(), "epoch", int64_t(s.epoch));
    service_snapshot(s, response.get());
    transport.reply(STDIN_FILENO, wire::dump(response.get()));
  }
}

void handle_group_sync(json_object *request, json_object *response) {
  const auto group = wire::number(request, "group_id");
  const auto functions = wire::number(request, "func_switch");
  const auto hotwordVersion = wire::number(request, "hotword_version");
  if (!getenv("WETYPE_NETWORK_LIVE") || group < 0 || functions < 0 ||
      hotwordVersion < 0 || (!group && (functions || hotwordVersion))) {
    wire::put(response, "error",
              std::string("network disabled or invalid device group"));
    return;
  }
  configure_group_sync(group, functions, hotwordVersion, 0);
  wire::boolean(response, "requested", true);
  wire::put(response, "group_id", group);
  wire::put(response, "func_switch", functions);
  wire::put(response, "hotword_version", hotwordVersion);
}

void handle_hotword(const std::string &op, json_object *request,
                    json_object *response) {
  if (!wait_user_data()) {
    wire::put(response, "error",
              std::string("user dictionary is still loading"));
    return;
  }
  if (op == "hotword_set") {
    auto id = wire::str(request, "id"), key = wire::str(request, "key"),
         words = wire::str(request, "words");
    if (id.size() > 256 || key.size() > 256 || words.size() > 16384 ||
        (id.empty() && words.empty())) {
      wire::put(response, "error", std::string("invalid hotword"));
    } else {
      HotWord item{};
      item.id = id.empty() ? nullptr : id.data();
      item.idlen = id.size();
      item.key = key.empty() ? nullptr : key.data();
      item.keylen = key.size();
      item.words = words.empty() ? nullptr : words.data();
      item.wordslen = words.size();
      item.flag = 0; // Do not transplant Android enum values into this ABI.
      bool ok =
          ((bool (*)(HotWord))syms.at("_wxime_set_user_hot_word"))(item);
      if (!ok)
        wire::put(response, "error",
                  std::string("original engine rejected hotword"));
    }
  }
  auto *array = json_object_new_array();
  ((void (*)(decltype(&hotword_collect), void *))syms.at(
      "_wxime_get_user_hot_word"))(hotword_collect, array);
  json_object_object_add(response, "hotwords", array);
}

bool ensure_session(SessionMap &sessions, uint64_t client,
                    json_object *request, ServiceTransport &transport,
                    uint64_t restoreRevision, json_object *response) {
  if (sessions.count(client))
    return true;
  if (sessions.size() >= 64) {
    wire::put(response, "error", std::string("session limit"));
    return false;
  }
  auto state = std::make_unique<ServiceSession>();
  state->revision = restoreRevision;
  if (transport.supportsUpdates() &&
      wire::number(request, "candidate_updates", 0))
    state->transport = &transport;
  alignas(16) unsigned char config[2048]{};
  config[1] = 1;
  if (getenv("WETYPE_NETWORK_LIVE"))
    configure_cloud_session(config, wire::number(request, "cloud_candidates", 1));
  if (wire::number(request, "smart_input", 1)) {
    for (unsigned offset : {0x8u, 0x9u, 0xau, 0xbu, 0xcu})
      config[offset] = 1;
  }
  config[0x0d] = wire::number(request, "fuzzy_nl", 0);
  config[0x0e] = wire::number(request, "fuzzy_rl", 0);
  config[0x0f] = wire::number(request, "fuzzy_hf", 0);
  config[0x10] = wire::number(request, "fuzzy_gk", 0);
  config[0x11] = wire::number(request, "fuzzy_an_ang", 0);
  config[0x12] = wire::number(request, "fuzzy_ian_iang", 0);
  config[0x13] = wire::number(request, "fuzzy_uan_uang", 0);
  config[0x14] = wire::number(request, "fuzzy_c_ch", 0);
  config[0x15] = wire::number(request, "fuzzy_s_sh", 0);
  config[0x16] = wire::number(request, "fuzzy_z_zh", 0);
  config[0x17] = wire::number(request, "fuzzy_hui_fei", 0);
  config[0x18] = wire::number(request, "fuzzy_en_eng", 0);
  config[0x19] = wire::number(request, "fuzzy_in_ing", 0);
  config[0x1a] = wire::number(request, "fuzzy_on_ong", 0);
  config[0x1b] = wire::number(request, "fuzzy_huang_wang", 0);
  config[0x1c] = wire::number(request, "fuzzy_un_ong", 0);
  config[0x1d] = wire::number(request, "fuzzy_un_iong", 0);
  config[0x1e] = wire::number(request, "fuzzy_an_ai", 0);
  config[0x1f] = wire::number(request, "fuzzy_eng_ong", 0);
  if (wire::number(request, "emoji_recommend", 1)) {
    config[0x34] = wire::number(request, "normal_emoji", 1);
    config[0x35] = wire::number(request, "kaomoji", 1);
    config[0x39] = wire::number(request, "symbol_emoji", 1);
  }
  // Calendar::Impl enables the original English date/time aliases.
  config[0x127] = 1;
  *(uint32_t *)(config + 0xb8) =
      wire::number(request, "traditional", 0) ? 1 : 0;
  state->engine = create_service_session(config);
  if (!state->engine)
    _exit(91);
  ((void (*)(uint64_t, decltype(&service_listener), void *))syms.at(
      "_wxime_add_session_listener"))(state->engine, service_listener,
                                      state.get());
  sessions[client] = std::move(state);
  return true;
}

void handle_session_operation(ServiceSession &s, std::string op,
                              json_object *request, json_object *response,
                              std::string &restoreInput,
                              std::string &restoreSelected,
                              size_t restoreCursor) {
  if (op == "select" && wire::number(request, "revision", -1) < 0 &&
      wire::number(request, "index") == 0) {
    std::lock_guard<std::mutex> lock(s.mutex);
    if (s.candidates.empty())
      op = "raw";
  }
  if (op != "poll" && op != "open" && op != "select") {
    std::lock_guard<std::mutex> lock(s.mutex);
    s.published.clear();
  }
  std::string cursorCommit;
  int64_t cursorCommitPosition = -1;
  if (op == "reconfigure") {
    if (!restoreSelected.empty()) {
      std::lock_guard<std::mutex> lock(s.mutex);
      s.commits.push_back(std::move(restoreSelected));
    }
    for (char key : restoreInput) {
      s.preedit += key;
      s.cursor = s.preedit.size();
      ((void (*)(uint64_t, const char *, uint32_t, const void *,
                 uint32_t))syms.at("_wxime_process_input"))(s.engine, &key, 1,
                                                            nullptr, 0);
    }
    s.cursor = std::min(restoreCursor, s.preedit.size());
    if (s.cursor != s.preedit.size())
      ((void (*)(uint64_t, uint32_t))syms.at("_wxime_reset_internal_cursor"))(
          s.engine, uint32_t(s.preedit.size() - s.cursor));
  } else if (op == "predict") {
    auto before = wire::str(request, "before");
    if (before.size() > 4096 || s.pending) {
      wire::put(response, "error", std::string("invalid prediction context"));
    } else {
      using Surround =
          void (*)(uint64_t, const char *, uint32_t, const char *, uint32_t,
                   const char *, uint32_t, int);
      ((Surround)syms.at("_wxime_set_text_around_cursor"))(
          s.engine, before.data(), before.size(), "", 0, "", 0, 0);
      ((void (*)(uint64_t))syms.at("_wxime_get_most_likely_sequel"))(s.engine);
    }
  } else if (op == "key") {
    auto key = wire::str(request, "key");
    if (key.size() != 1 || (unsigned char)key[0] < 32 ||
        (unsigned char)key[0] > 126)
      _exit(90);
    if (s.preedit.size() >= 128 || s.selected.size() >= 384) {
      wire::put(response, "error", std::string("composition limit"));
    } else {
      s.cursor = std::min(s.cursor, s.preedit.size());
      s.preedit.insert(s.cursor, key);
      s.cursor += key.size();
      ((void (*)(uint64_t, const char *, uint32_t, const void *,
                 uint32_t))syms.at("_wxime_process_input"))(
          s.engine, key.data(), 1, nullptr, 0);
    }
  } else if (op == "punctuation") {
    static const std::map<std::string, std::string> map = {
        {",", "，"}, {".", "。"}, {";", "；"}, {":", "："},
        {"?", "？"}, {"!", "！"}, {"'", "'"},  {"/", "、"}};
    auto key = wire::str(request, "key");
    auto it = map.find(key);
    if (key.size() != 1 || (unsigned char)key[0] < 0x20 ||
        (unsigned char)key[0] > 0x7e)
      _exit(90);
    auto mapped = wire::str(request, "mapped");
    if (mapped.size() > 32 || mapped.find('\0') != std::string::npos)
      _exit(90);
    auto pairCursor = wire::number(request, "pair_cursor", -1);
    if (pairCursor < -1 || pairCursor > 32)
      _exit(90);
    if (!s.preedit.empty() || !s.selected.empty())
      service_select(s, 0);
    if (!s.preedit.empty() || !s.selected.empty()) {
      auto raw = s.selected + s.preedit;
      ((void (*)(uint64_t))syms.at("_wxime_reset_session"))(s.engine);
      std::lock_guard<std::mutex> lock(s.mutex);
      s.commits.push_back(raw);
      clear_service_composition(s);
    }
    if (pairCursor >= 0 && !mapped.empty()) {
      cursorCommit = mapped;
      cursorCommitPosition = pairCursor;
    } else {
      std::lock_guard<std::mutex> lock(s.mutex);
      s.commits.push_back(
          !mapped.empty()
              ? mapped
              : (it != map.end() &&
                         wire::number(request, "chinese_punctuation", 1)
                     ? it->second
                     : key));
    }
  } else if (op == "backspace") {
    const bool selectedPinyin = !s.selected.empty();
    s.cursor = std::min(s.cursor, s.preedit.size());
    if (selectedPinyin)
      service_drop_last(s, true);
    else if (s.cursor) {
      s.preedit.erase(--s.cursor, 1);
      service_drop_last(s, false);
    }
  } else if (op == "move") {
    auto position = wire::number(request, "cursor", -1);
    if (position < int64_t(s.selected.size()) ||
        size_t(position) > s.selected.size() + s.preedit.size()) {
      wire::put(response, "error", std::string("invalid cursor"));
    } else {
      s.cursor = size_t(position) - s.selected.size();
      ((void (*)(uint64_t, uint32_t))syms.at("_wxime_reset_internal_cursor"))(
          s.engine, uint32_t(s.preedit.size() - s.cursor));
    }
  } else if (op == "delete") {
    s.cursor = std::min(s.cursor, s.preedit.size());
    if (s.cursor < s.preedit.size()) {
      const bool selectedPinyin = !s.selected.empty();
      ((void (*)(uint64_t, uint32_t))syms.at("_wxime_reset_internal_cursor"))(
          s.engine, uint32_t(s.preedit.size() - s.cursor - 1));
      service_drop_last(s, selectedPinyin);
      if (!selectedPinyin) {
        s.preedit.erase(s.cursor, 1);
        ((void (*)(uint64_t, uint32_t))syms.at("_wxime_reset_internal_cursor"))(
            s.engine, uint32_t(s.preedit.size() - s.cursor));
      }
    }
  } else if (op == "select") {
    auto expected = wire::number(request, "revision", -1);
    if (!service_select(s, wire::number(request, "index"), expected))
      wire::put(response, "error", std::string("stale candidate"));
  } else if (op == "reset" || op == "raw") {
    auto raw = s.selected + s.preedit;
    ((void (*)(uint64_t))syms.at("_wxime_reset_session"))(s.engine);
    std::lock_guard<std::mutex> lock(s.mutex);
    s.preserveCommitSpacing = false;
    clear_service_composition(s);
    if (op == "raw" && !raw.empty())
      s.commits.push_back(raw);
  } else if (op != "open" && op != "poll") {
    wire::put(response, "error", std::string("unknown operation"));
  }

  std::lock_guard<std::mutex> lock(s.mutex);
  const auto offset =
      op == "poll" &&
              wire::number(request, "revision", -1) == int64_t(s.revision)
          ? std::max<int64_t>(0, wire::number(request, "index"))
          : 0;
  service_snapshot(s, response, size_t(offset));
  if (!cursorCommit.empty()) {
    wire::put(response, "cursor_commit", cursorCommit);
    wire::put(response, "cursor_commit_position", cursorCommitPosition);
  }
}

} // namespace

void service_loop() {
  ServiceTransport transport;
  SessionMap sessions;
  printf("{\"event\":\"ready\",\"protocol\":1,\"backend\":\"original-wetype-"
         "native\",\"candidate_updates\":%s}\n",
         transport.supportsUpdates() ? "true" : "false");
  fflush(stdout);
  std::string line;
  int source = 0;
  while (transport.next(line, source)) {
    if (source < 0) {
      push_async_updates(sessions, transport);
      continue;
    }
    if (line.size() > 65536)
      _exit(90);
    auto request = wire::parse(line);
    if (!request || !json_object_is_type(request.get(), json_type_object)) {
      if (source == 0)
        _exit(90);
      transport.reply(source, "{\"error\":\"invalid JSON request\"}");
      continue;
    }
    auto op = wire::str(request.get(), "op");
    auto client = wire::number(request.get(), "session");
    auto seq = wire::number(request.get(), "seq");
    auto epoch = wire::number(request.get(), "epoch");
    if (source != 0 && op != "hotword_list" && op != "hotword_set" &&
        op != "group_sync") {
      transport.reply(source,
                      "{\"error\":\"management operation not allowed\"}");
      continue;
    }
    auto response = wire::object();
    wire::put(response.get(), "session", client);
    wire::put(response.get(), "seq", seq);
    wire::put(response.get(), "epoch", epoch);
    if (op == "quit")
      break;
    if (client <= 0 || seq < 0) {
      wire::put(response.get(), "error", std::string("invalid session"));
    } else if (op == "group_sync") {
      handle_group_sync(request.get(), response.get());
    } else if (op == "hotword_list" || op == "hotword_set") {
      handle_hotword(op, request.get(), response.get());
    } else if (op == "close") {
      auto it = sessions.find(client);
      if (it != sessions.end()) {
        ((void (*)(uint64_t))syms.at("_wxime_destroy_session"))(
            it->second->engine);
        sessions.erase(it);
      }
    } else {
      std::string restoreInput, restoreSelected;
      size_t restoreCursor = 0;
      uint64_t restoreRevision = 0;
      if (op == "reconfigure") {
        if (const auto previous = sessions.find(client);
            previous != sessions.end()) {
          {
            std::lock_guard<std::mutex> lock(previous->second->mutex);
            restoreInput = previous->second->preedit;
            restoreSelected = previous->second->selected;
            restoreCursor = previous->second->cursor;
            restoreRevision = previous->second->revision + 1;
          }
          ((void (*)(uint64_t))syms.at("_wxime_destroy_session"))(
              previous->second->engine);
          sessions.erase(previous);
        }
      }
      if (!ensure_session(sessions, client, request.get(), transport,
                          restoreRevision, response.get())) {
        transport.reply(source, wire::dump(response.get()));
        continue;
      }
      auto &s = *sessions.at(client);
      s.sequence = seq;
      s.epoch = epoch;
      s.predicting = op == "predict";
      {
        std::lock_guard<std::mutex> lock(s.mutex);
        s.extendedCandidates =
            wire::number(request.get(), "extended_candidates", 0);
      }
      handle_session_operation(s, op, request.get(), response.get(),
                               restoreInput, restoreSelected, restoreCursor);
    }
    transport.reply(source, wire::dump(response.get()));
  }
  for (auto &[client, s] : sessions)
    ((void (*)(uint64_t))syms.at("_wxime_destroy_session"))(s->engine);
  ((void (*)())syms.at("_wxime_finalize"))();
}
