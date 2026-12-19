#pragma once
#include <cstdint>
#include <signal.h>
#include <string>
#include <utility>
#include <vector>

struct DarwinTLSImage {
  uintptr_t descriptors = 0, descriptorBytes = 0;
  uintptr_t data = 0, dataBytes = 0, end = 0;
};

// The pinned C ABI has a 24-byte entry: an optional FD descriptor, path,
// type and version. It has no uniqueID field. Only one table for each type
// can be registered; the three Wubi tables all use type 524291.
struct NativeDict {
  void *asset;
  const char *path;
  uint32_t id, version;
};
struct NativeDictConfig {
  NativeDict *dicts;
  uint32_t count, padding;
  const char *user_path;
};
static_assert(sizeof(NativeDict) == 24 && sizeof(NativeDictConfig) == 24);

extern std::vector<std::pair<uintptr_t, std::string>> address_names;
extern std::vector<std::pair<uintptr_t, uintptr_t>> mapped_image_ranges;
extern std::vector<DarwinTLSImage> tls_images;
extern std::string active_libcxx_path;
extern uintptr_t stack_guard;
extern bool service_mode;
extern std::string workspace_root;
extern std::string user_dictionary_path;
extern std::string upstream_app_version;

#include <map>
extern std::map<std::string, uintptr_t> syms;

bool wait_user_data();
void notify_user_data_ready();
bool original_cpu_supported();
void show_address(uintptr_t pc);
bool address_is_in_mapped_image(const void *value);
void crash(int sig, siginfo_t *info, void *ctx);
void exception_callback(const char *s, unsigned len);
void engine_log(int level, const char *s);
void add_dictionary(const std::string &path, uint32_t id, uint32_t version);
bool configure_dictionaries();
size_t dictionary_count();
