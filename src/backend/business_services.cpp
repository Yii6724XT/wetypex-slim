#define _GNU_SOURCE 1
#include "business_services.hpp"
#include "../common/json.hpp"
#include "darwin_shims.hpp"
#include "host_state.hpp"
#include "protobuf_lite.hpp"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dlfcn.h>
#include <fcntl.h>
#include <fstream>
#include <iterator>
#include <mutex>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace {

struct CapiNetworkLogin {
  const char *device_name;
  uint32_t device_name_len, pad0;
  const char *channel_id;
  uint32_t channel_id_len, pad1;
  const char *device_code;
  uint32_t device_code_len;
  bool debug;
  unsigned char pad2[3];
  uint32_t log_level;
  uint32_t reserved;
};
static_assert(sizeof(CapiNetworkLogin) == 56);

// wxime_network_login takes this object by value. The Android JNI bridge
// reserves the first 16 bytes before these fields, making the full ABI object
// 72 bytes. appVer is supplied by the earlier wxime_initialize config.
struct CapiNetworkLoginArgument {
  unsigned char reserved[16];
  CapiNetworkLogin info;
};
static_assert(sizeof(CapiNetworkLoginArgument) == 72);

struct BusinessNetworkConfig {
  uint32_t platform, pad0;
  const char *app_version;
  const char *device_name;
  const char *channel_id;
  const char *device_code;
  const char *system_version;
  uint8_t package_type;
  unsigned char pad1[7];
};
static_assert(sizeof(BusinessNetworkConfig) == 56);

struct BusinessConfig {
  uint32_t log_level, pad0;
  void (*log)(int, const char *);
  const char *work_path;
  bool use_debug_net;
  unsigned char pad1[7];
  const char *uin;
  uint32_t scene, pad2;
  BusinessNetworkConfig *network;
  bool need_get_uin;
  unsigned char pad3[7];
  const char *unique_id;
};
static_assert(sizeof(BusinessConfig) == 72);

struct TaskOption {
  uint32_t timeout_ms;
  uint8_t retry_times;
  bool enable_socket_callback;
  uint16_t pad;
  uint32_t network_type;
  bool need_network_extra_json;
  unsigned char trailing_pad[3];
};
static_assert(sizeof(TaskOption) == 16);

struct BusinessIdentity {
  std::string model;
  std::string unique_id;
  std::string device_code;
  unsigned long long uin = 0;
};

std::atomic<int> business_init_callback_count{0};
std::atomic<int> business_init_error{-1};
std::atomic<bool> business_init_has_uin{false};
std::atomic<unsigned long long> business_init_uin{0};
std::atomic<int> business_task_callback_count{0};
std::atomic<int> business_task_error{-1};
std::mutex business_task_mutex;
std::vector<unsigned char> business_task_response;

void business_log(int level, const char *message) {
  fprintf(stderr, "BUSINESS[%d] %s\n", level, message ? message : "");
}
void business_init_callback(void *, int error, bool has_uin,
                            unsigned long long uin) {
  business_init_error = error;
  if (has_uin) {
    business_init_has_uin = true;
    business_init_uin = uin;
  }
  ++business_init_callback_count;
}
void business_status_callback(void *, int) {}
void business_push_callback(int, const char *, uint32_t) {}
void business_network_callback(bool) {}
void business_user_callback(void *) {}
void business_flush_callback() {}
void business_task_callback(void *, int, int error, const char *data,
                            uint32_t size, const char *, uint32_t, const char *,
                            uint32_t) {
  {
    std::lock_guard lock(business_task_mutex);
    business_task_response.assign(data, data ? data + size : data);
  }
  business_task_error = error;
  business_task_callback_count.fetch_add(1, std::memory_order_release);
}

BusinessIdentity load_business_identity(const char *path) {
  BusinessIdentity identity;
  if (!path || !*path)
    return identity;
  std::ifstream file(path);
  std::stringstream buffer;
  if (!file)
    return identity;
  buffer << file.rdbuf();
  auto json = wire::parse(buffer.str());
  if (!json)
    return identity;
  identity.model = wire::str(json.get(), "model");
  identity.unique_id = wire::str(json.get(), "unique_id");
  identity.device_code = wire::str(json.get(), "device_code");
  identity.uin = wire::number(json.get(), "uin");
  return identity;
}

bool save_business_identity(const char *path,
                            const BusinessIdentity &identity) {
  if (!path || !*path || !identity.uin)
    return false;
  auto json = wire::object();
  wire::put(json.get(), "version", int64_t(1));
  wire::put(json.get(), "model", identity.model);
  wire::put(json.get(), "unique_id", identity.unique_id);
  wire::put(json.get(), "device_code", identity.device_code);
  wire::put(json.get(), "uin", static_cast<int64_t>(identity.uin));
  std::string data = wire::dump(json.get()) + "\n";
  std::string temporary = std::string(path) + ".tmp";
  int fd = open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (fd < 0)
    return false;
  size_t offset = 0;
  while (offset < data.size()) {
    ssize_t written = write(fd, data.data() + offset, data.size() - offset);
    if (written < 0 && errno == EINTR)
      continue;
    if (written <= 0) {
      close(fd);
      unlink(temporary.c_str());
      return false;
    }
    offset += written;
  }
  bool synced = fsync(fd) == 0;
  bool closed = close(fd) == 0;
  bool ok = synced && closed && rename(temporary.c_str(), path) == 0;
  if (ok)
    chmod(path, 0600);
  else
    unlink(temporary.c_str());
  return ok;
}

void ensure_identity_fields(BusinessIdentity &identity) {
  if (identity.model.empty()) {
    const char *model = getenv("WETYPE_DEVICE_MODEL");
    identity.model = model && *model ? model : "LINUX";
  }
  if (identity.unique_id.empty()) {
    unsigned char uuid_bytes[16]{};
    if (shim_sec_random_copy_bytes(nullptr, sizeof(uuid_bytes), uuid_bytes))
      _exit(93);
    uuid_bytes[6] = (uuid_bytes[6] & 0x0f) | 0x40;
    uuid_bytes[8] = (uuid_bytes[8] & 0x3f) | 0x80;
    char unique_id[37]{};
    snprintf(unique_id, sizeof(unique_id),
             "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-"
             "%02x%02x%02x%02x%02x%02x",
             uuid_bytes[0], uuid_bytes[1], uuid_bytes[2], uuid_bytes[3],
             uuid_bytes[4], uuid_bytes[5], uuid_bytes[6], uuid_bytes[7],
             uuid_bytes[8], uuid_bytes[9], uuid_bytes[10], uuid_bytes[11],
             uuid_bytes[12], uuid_bytes[13], uuid_bytes[14], uuid_bytes[15]);
    identity.unique_id = unique_id;
  }
  if (identity.device_code.empty()) {
    char code[1024]{};
    size_t length = 0;
    ((void (*)(uint32_t, const char *, uint32_t, char *, size_t *))syms.at(
        "_business_generate_device_code_v2"))(
        5, identity.model.c_str(), identity.model.size(), code, &length);
    if (!length || length > sizeof(code))
      _exit(93);
    identity.device_code.assign(code, length);
  }
}

uint32_t detect_operation_subcommand() {
  if (getenv("WETYPE_PAIRING_CODE")) return 30;
  if (getenv("WETYPE_PAIRING_STATUS_CODE")) return 40;
  if (getenv("WETYPE_CONFIRM_BIND_ID")) return 32;
  if (getenv("WETYPE_GROUP_INFO")) return 34;
  if (getenv("WETYPE_UNBIND_UIN")) return 35;
  if (getenv("WETYPE_SEND_CLIPBOARD")) return 36;
  if (getenv("WETYPE_SEND_CLIPBOARD_IMAGE")) return 36;
  if (getenv("WETYPE_SEND_CLIPBOARD_IMAGE_COS")) return 36;
  if (getenv("WETYPE_APPLY_COS_TOKEN")) return 60;
  if (getenv("WETYPE_SET_FUNCTIONS")) return 39;
  return 0;
}

std::vector<unsigned char> build_business_request(
    uint32_t subcommand, const BusinessIdentity &identity,
    unsigned long long uin) {
  std::vector<unsigned char> request;
  if (subcommand != 60) {
    protobuf_uint(request, 1, uin);
    protobuf_uint(request, 2, 5);
  }
  if (subcommand == 30) {
    std::vector<unsigned char> device;
    protobuf_string(device, 1, identity.model);
    protobuf_uint(device, 2, 5);
    protobuf_string(device, 4, upstream_app_version);
    protobuf_uint(device, 5, 1);
    protobuf_string(request, 3,
                    std::string(reinterpret_cast<const char *>(device.data()),
                                device.size()));
  } else if (subcommand == 40) {
    protobuf_string(request, 3, getenv("WETYPE_PAIRING_STATUS_CODE"));
  } else if (subcommand == 32) {
    protobuf_string(request, 3, getenv("WETYPE_CONFIRM_BIND_ID"));
  } else if (subcommand == 34) {
    protobuf_uint(request, 3, 31);
    // GetGroupInfoReq.current_clipboard_version. Both native desktop clients
    // send their last accepted version as the synchronization cursor.
    protobuf_uint(request, 4,
                  strtoull(getenv("WETYPE_GROUP_INFO"), nullptr, 10));
  } else if (subcommand == 35) {
    protobuf_uint(request, 3,
                  strtoull(getenv("WETYPE_UNBIND_UIN"), nullptr, 10));
  } else if (subcommand == 39) {
    protobuf_uint(request, 3, strtoull(getenv("WETYPE_GROUP_ID"), nullptr, 10));
    protobuf_uint(request, 4,
                  strtoull(getenv("WETYPE_SET_FUNCTIONS"), nullptr, 10));
  } else if (subcommand == 36) {
    std::vector<unsigned char> clipboard;
    if (const char *cosJsonPath = getenv("WETYPE_SEND_CLIPBOARD_IMAGE_COS")) {
      std::ifstream jsonFile(cosJsonPath, std::ios::binary);
      std::string bytes(16385, '\0');
      jsonFile.read(bytes.data(), bytes.size());
      bytes.resize(jsonFile.gcount());
      if (bytes.empty() || bytes.size() > 16384 || jsonFile.bad())
        _exit(93);
      auto descriptor = wire::parse(bytes);
      if (!descriptor ||
          !json_object_is_type(descriptor.get(), json_type_object))
        _exit(93);
      protobuf_uint(clipboard, 2, 6); // TypeImage (COS JSON)
      protobuf_string(clipboard, 6, bytes);
    } else if (const char *imagePath = getenv("WETYPE_SEND_CLIPBOARD_IMAGE")) {
      std::ifstream image(imagePath, std::ios::binary);
      std::string bytes((std::istreambuf_iterator<char>(image)), {});
      if (bytes.empty() || bytes.size() > 8388608)
        _exit(93);
      protobuf_uint(clipboard, 2, 5); // TypeImageOri
      protobuf_string(clipboard, 6, bytes);
    } else {
      std::string text = getenv("WETYPE_SEND_CLIPBOARD");
      protobuf_uint(clipboard, 2, 1); // TypeTextOri
      protobuf_string(clipboard, 3, text);
      protobuf_string(clipboard, 6, text);
    }
    protobuf_string(
        request, 3,
        std::string(reinterpret_cast<const char *>(clipboard.data()),
                    clipboard.size()));
    protobuf_uint(request, 4, strtoull(getenv("WETYPE_GROUP_ID"), nullptr, 10));
    timespec now{};
    clock_gettime(CLOCK_REALTIME, &now);
    protobuf_uint(request, 5,
                  uint64_t(now.tv_sec) * 1000 + now.tv_nsec / 1000000);
  } else if (subcommand == 60) {
    std::string param = getenv("WETYPE_APPLY_COS_TOKEN");
    if (param.size() > 1024)
      _exit(93);
    protobuf_uint(request, 1, 6); // biz = 6 (clipboard)
    if (!param.empty())
      protobuf_string(request, 2, param);
    protobuf_uint(request, 3, 3); // HTTPMethod = 3
  }
  return request;
}

int execute_business_task(uint32_t subcommand,
                          const std::vector<unsigned char> &request) {
  business_task_callback_count = 0;
  business_task_error = -1;
  {
    std::lock_guard lock(business_task_mutex);
    business_task_response.clear();
  }
  TaskOption option{5000u, uint8_t(3), false, 0, 0, false, {}};
  using StartTask =
      int (*)(uint32_t, uint32_t, const char *, uint32_t, void *,
              void (*)(void *, int, int, const char *, uint32_t, const char *,
                       uint32_t, const char *, uint32_t),
              const TaskOption *);
  int pairing_task = -1;
  for (unsigned attempt = 0; attempt < 10; ++attempt) {
    business_task_callback_count = 0;
    business_task_error = -1;
    pairing_task =
        ((StartTask)syms.at("_business_net_start_task_with_option"))(
            4814, subcommand, reinterpret_cast<const char *>(request.data()),
            request.size(), nullptr, business_task_callback, &option);
    for (unsigned wait = 0;
         wait < 60 &&
         !business_task_callback_count.load(std::memory_order_acquire);
         ++wait)
      usleep(100000);
    if (business_task_error != 200007)
      break;
    usleep(300000);
  }
  return pairing_task;
}

void parse_and_emit_business_report(uint32_t subcommand, int pairing_task,
                                    const BusinessIdentity &identity) {
  auto calls = ((unsigned (*)())dlsym(RTLD_DEFAULT, "wcwss_bridge_calls"))();
  auto sends = ((unsigned (*)())dlsym(RTLD_DEFAULT, "wcwss_bridge_sends"))();
  auto receives =
      ((unsigned (*)())dlsym(RTLD_DEFAULT, "wcwss_bridge_receives"))();

  std::string response_match_code =
      subcommand == 30 ? protobuf_string_field(business_task_response, 2)
                       : std::string();
  std::string response_bind_id =
      subcommand == 40 ? protobuf_string_field(business_task_response, 2)
                       : std::string();
  uint64_t response_status =
      subcommand == 40 ? protobuf_uint_field(business_task_response, 1, UINT64_MAX)
                       : UINT64_MAX;
  uint64_t response_show_reconfirm =
      subcommand == 40 ? protobuf_uint_field(business_task_response, 3, 0) : 0;
  uint64_t response_error_code = UINT64_MAX;
  if (subcommand == 30 || subcommand == 32 || subcommand == 35 ||
      subcommand == 36 || subcommand == 39)
    response_error_code =
        protobuf_uint_field(business_task_response, 1, UINT64_MAX);
  uint64_t response_group_id =
      subcommand == 32 ? protobuf_uint_field(business_task_response, 2, 0) : 0;

  uint64_t response_func_switch = 0, response_clipboard_version = 0,
           response_hotword_version = 0;
  uint64_t response_clipboard_type = 0, response_clipboard_expire_at = 0,
           response_clipboard_expiration = 0, response_clipboard_from_uin = 0;
  std::string response_clipboard_binary, response_clipboard;
  auto devices = wire::Json(json_object_new_array());

  if (subcommand == 34) {
    response_error_code =
        protobuf_uint_field(business_task_response, 2, UINT64_MAX);
    auto groups = protobuf_messages_field(business_task_response, 1);
    if (!groups.empty()) {
      auto group = std::move(groups.front());
      response_group_id = protobuf_uint_field(group, 1, 0);
      response_func_switch = protobuf_uint_field(group, 5, 0);
      auto hotwords = protobuf_messages_field(group, 4);
      if (!hotwords.empty())
        response_hotword_version = protobuf_uint_field(hotwords.front(), 1, 0);
      auto clips = protobuf_messages_field(group, 3);
      if (!clips.empty()) {
        response_clipboard_version = protobuf_uint_field(clips.front(), 1, 0);
        response_clipboard_type = protobuf_uint_field(clips.front(), 2, 0);
        response_clipboard = protobuf_string_field(clips.front(), 3);
        response_clipboard_expire_at = protobuf_uint_field(clips.front(), 4, 0);
        response_clipboard_expiration =
            protobuf_uint_field(clips.front(), 5, 0);
        response_clipboard_binary = protobuf_string_field(clips.front(), 6);
        response_clipboard_from_uin = protobuf_uint_field(clips.front(), 7, 0);
        if (response_clipboard.empty() && response_clipboard_type == 1)
          response_clipboard = response_clipboard_binary;
      }
      for (auto &bound : protobuf_messages_field(group, 2)) {
        auto item = wire::object();
        wire::put(item.get(), "uin", int64_t(protobuf_uint_field(bound, 1, 0)));
        auto infos = protobuf_messages_field(bound, 2);
        if (!infos.empty()) {
          wire::put(item.get(), "name",
                    protobuf_string_field(infos.front(), 1));
          wire::put(item.get(), "platform",
                    int64_t(protobuf_uint_field(infos.front(), 2, 0)));
          wire::put(item.get(), "bind_time",
                    int64_t(protobuf_uint_field(infos.front(), 3, 0)));
          wire::put(item.get(), "client_version",
                    protobuf_string_field(infos.front(), 4));
        }
        json_object_array_add(devices.get(), item.release());
      }
    }
  }
  if (subcommand == 36)
    response_clipboard_version =
        protobuf_uint_field(business_task_response, 2, 0);

  std::string response_cos_download_url, response_cos_upload_url;
  uint64_t response_cos_file_size_limit_in_kb = 0;
  if (subcommand == 60) {
    response_cos_download_url =
        protobuf_string_field(business_task_response, 4);
    response_cos_upload_url = protobuf_string_field(business_task_response, 5);
    response_cos_file_size_limit_in_kb =
        protobuf_uint_field(business_task_response, 6, 0);
    response_error_code =
        (!response_cos_upload_url.empty() && !response_cos_download_url.empty())
            ? 0
            : UINT64_MAX;
  }

  auto report = wire::object();
  wire::put(report.get(), "business_initialize_result", int64_t(0));
  wire::put(report.get(), "callback_count",
            int64_t(business_init_callback_count.load()));
  wire::put(report.get(), "callback_error",
            int64_t(business_init_error.load()));
  wire::put(report.get(), "has_uin", bool(business_init_has_uin));
  wire::put(report.get(), "uin", int64_t(business_init_uin.load()));
  wire::put(report.get(), "device_code_bytes",
            int64_t(identity.device_code.size()));
  wire::put(report.get(), "bridge_calls", int64_t(calls));
  wire::put(report.get(), "sends", int64_t(sends));
  wire::put(report.get(), "receives", int64_t(receives));
  wire::put(report.get(), "pairing_task", int64_t(pairing_task));
  wire::put(report.get(), "pairing_callback_count",
            int64_t(business_task_callback_count.load()));
  wire::put(report.get(), "pairing_error", int64_t(business_task_error.load()));
  wire::put(report.get(), "pairing_response_bytes",
            int64_t(business_task_response.size()));
  wire::put(report.get(), "operation_subcommand", int64_t(subcommand));
  wire::put(report.get(), "response_error_code", int64_t(response_error_code));
  wire::put(report.get(), "match_code", response_match_code);
  wire::put(report.get(), "status", int64_t(response_status));
  wire::put(report.get(), "bind_id", response_bind_id);
  wire::put(report.get(), "show_reconfirm", bool(response_show_reconfirm));
  wire::put(report.get(), "group_id", int64_t(response_group_id));
  wire::put(report.get(), "func_switch", int64_t(response_func_switch));
  wire::put(report.get(), "clipboard_version",
            int64_t(response_clipboard_version));
  wire::put(report.get(), "hotword_version", int64_t(response_hotword_version));
  wire::put(report.get(), "clipboard", response_clipboard);
  wire::put(report.get(), "clipboard_type", int64_t(response_clipboard_type));
  wire::put(report.get(), "clipboard_expire_at",
            int64_t(response_clipboard_expire_at));
  wire::put(report.get(), "clipboard_expiration",
            int64_t(response_clipboard_expiration));
  wire::put(report.get(), "clipboard_from_uin",
            int64_t(response_clipboard_from_uin));
  wire::put(report.get(), "clipboard_binary",
            !response_clipboard_binary.empty()
                ? base64_encode(response_clipboard_binary)
                : std::string());
  if (subcommand == 60) {
    wire::put(report.get(), "cos_download_url", response_cos_download_url);
    wire::put(report.get(), "cos_upload_url", response_cos_upload_url);
    wire::put(report.get(), "cos_file_size_limit_in_kb",
              int64_t(response_cos_file_size_limit_in_kb));
  }
  json_object_object_add(report.get(), "devices", devices.release());
  puts(wire::dump(report.get()).c_str());
  fflush(stdout);
}

} // namespace

void network_login_service(bool exit_after, bool emit_result,
                           bool wait_for_transport) {
  const char *uin = getenv("WETYPE_CORE_UIN");
  if (uin && *uin) {
    const size_t uinLength = strlen(uin);
    const bool numeric =
        uinLength <= 31 &&
        std::all_of(uin, uin + uinLength, [](unsigned char value) {
          return value >= '0' && value <= '9';
        });
    if (numeric)
      ((bool (*)(const char *, uint32_t))syms.at("_wxime_reset_user_id"))(
          uin, uint32_t(uinLength));
  }
  const char *seed = getenv("WETYPE_DEVICE_MODEL");
  if (!seed || !*seed)
    seed = "LINUX";
  char generated_code[1024]{};
  const char *code = getenv("WETYPE_CORE_DEVICE_CODE");
  size_t length = code && *code ? strlen(code) : 0;
  if (!length) {
    ((void (*)(uint32_t, const char *, uint32_t, char *, size_t *))syms.at(
        "_net_generate_device_code_v2"))(5, seed, strlen(seed), generated_code,
                                         &length);
    code = generated_code;
  }
  CapiNetworkLoginArgument login{};
  login.info.device_name = seed;
  login.info.device_name_len = strlen(seed);
  login.info.channel_id = "";
  login.info.channel_id_len = 0;
  login.info.device_code = code;
  login.info.device_code_len = length;
  login.info.log_level = 2;
  ((void (*)(CapiNetworkLoginArgument))syms.at("_wxime_network_login"))(login);
  auto stateFn = ((int (*)())dlsym(RTLD_DEFAULT, "wcwss_bridge_state"));
  auto errorFn = ((int (*)())dlsym(RTLD_DEFAULT, "wcwss_bridge_error"));
  unsigned waits =
      wait_for_transport ? (getenv("WETYPE_NETWORK_LIVE") ? 120 : 3) : 0;
  while (waits-- && !stateFn())
    usleep(100000);
  if (wait_for_transport && getenv("WETYPE_NETWORK_LIVE") && stateFn() == 1)
    usleep(2000000);
  auto calls = ((unsigned (*)())dlsym(RTLD_DEFAULT, "wcwss_bridge_calls"))();
  auto sends = ((unsigned (*)())dlsym(RTLD_DEFAULT, "wcwss_bridge_sends"))();
  auto receives =
      ((unsigned (*)())dlsym(RTLD_DEFAULT, "wcwss_bridge_receives"))();
  if (emit_result) {
    fprintf(stdout,
            "{\"network_login_returned\":true,\"device_code_bytes\":%zu,"
            "\"bridge_calls\":%u,\"transport_state\":%d,"
            "\"transport_error\":%d,\"sends\":%u,\"receives\":%u,"
            "\"server_contacted\":%s}\n",
            length, calls, stateFn(), errorFn(), sends, receives,
            getenv("WETYPE_NETWORK_LIVE") ? "true" : "false");
    fflush(stdout);
  }
  if (!exit_after)
    return;
  ((void (*)())syms.at("_wxime_network_logout"))();
  _exit(length ? 0 : 1);
}

void business_service() {
  const char *identity_path = getenv("WETYPE_IDENTITY_FILE");
  BusinessIdentity identity = load_business_identity(identity_path);
  ensure_identity_fields(identity);

  unsigned long long starting_uin = identity.uin;
  business_init_callback_count = 0;
  business_init_error = -1;
  business_init_has_uin = starting_uin != 0;
  business_init_uin = starting_uin;
  std::string existing_uin =
      starting_uin ? std::to_string(starting_uin) : std::string();
  const char *business_work = getenv("WETYPE_WORK_DIR");
  const std::string default_business_work = workspace_root + "/business";
  if (!business_work || !*business_work)
    business_work = default_business_work.c_str();
  mkdir(business_work, 0700);

  BusinessNetworkConfig network{5,
                                0,
                                upstream_app_version.c_str(),
                                identity.model.c_str(),
                                "",
                                identity.device_code.c_str(),
                                "15.2.0",
                                3,
                                {}};
  BusinessConfig config{1,
                        0,
                        business_log,
                        business_work,
                        false,
                        {},
                        existing_uin.c_str(),
                        2,
                        0,
                        &network,
                        !starting_uin,
                        {},
                        identity.unique_id.c_str()};
  using Initialize = void (*)(
      BusinessConfig *, void *, void (*)(void *, int, bool, unsigned long long),
      void (*)(void *, int), void (*)(int, const char *, uint32_t),
      void (*)(bool), void (*)(void *), void (*)());
  ((Initialize)syms.at("_business_initialize"))(
      &config, nullptr, business_init_callback, business_status_callback,
      business_push_callback, business_network_callback, business_user_callback,
      business_flush_callback);

  unsigned waits = getenv("WETYPE_NETWORK_LIVE") ? 120 : 3;
  while (waits-- && !business_init_callback_count)
    usleep(100000);
  if (business_init_error == 0 && business_init_uin) {
    identity.uin = business_init_uin.load();
    save_business_identity(identity_path, identity);
  }

  const uint32_t subcommand = detect_operation_subcommand();
  int pairing_task = -1;
  if (subcommand && business_init_error == 0 && business_init_has_uin) {
    char uin_text[32]{};
    snprintf(uin_text, sizeof(uin_text), "%llu", business_init_uin.load());
    if (!starting_uin) {
      ((void (*)(const char *))syms.at("_business_reset_uin"))(uin_text);
      usleep(750000);
    }
    const auto request =
        build_business_request(subcommand, identity, business_init_uin.load());
    pairing_task = execute_business_task(subcommand, request);
  }

  parse_and_emit_business_report(subcommand, pairing_task, identity);
  // The original report service owns delayed timers that may outlive this
  // command. This command is isolated and short lived; the OS reclaims them.
  _exit(0);
}
