#define _GNU_SOURCE 1
#include "business_services.hpp"
#include "business_protocol.hpp"
#include "host_state.hpp"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <mutex>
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

  BusinessTaskResult result;
  result.initCallbackCount = business_init_callback_count.load();
  result.initError = business_init_error.load();
  result.initHasUin = business_init_has_uin.load();
  result.initUin = business_init_uin.load();
  result.pairingTask = pairing_task;
  result.taskCallbackCount = business_task_callback_count.load();
  result.taskError = business_task_error.load();
  {
    std::lock_guard lock(business_task_mutex);
    result.taskResponse = business_task_response;
  }
  parse_and_emit_business_report(subcommand, result, identity);
  // The original report service owns delayed timers that may outlive this
  // command. This command is isolated and short lived; the OS reclaims them.
  _exit(0);
}
