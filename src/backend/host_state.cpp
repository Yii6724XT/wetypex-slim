#define _GNU_SOURCE 1
#include "host_state.hpp"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <dlfcn.h>
#include <mutex>
#include <ucontext.h>
#include <unistd.h>

std::map<std::string, uintptr_t> syms;
std::vector<std::pair<uintptr_t, std::string>> address_names;
std::vector<std::pair<uintptr_t, uintptr_t>> mapped_image_ranges;
std::vector<DarwinTLSImage> tls_images;
std::string active_libcxx_path = "libc++.so.1";
uintptr_t stack_guard = 0xa35197bd82e436c1ULL;
bool service_mode = false;
std::string workspace_root = "/work";
std::string user_dictionary_path = "/work/userDict";
std::string upstream_app_version = "3.0.4(702)";

namespace {
std::mutex userDataMutex;
std::condition_variable userDataLoaded;
bool userDataReady = false;
std::deque<std::string> dictionaryPaths;
std::vector<NativeDict> dictionarySet;
} // namespace

bool wait_user_data() {
  std::unique_lock<std::mutex> lock(userDataMutex);
  return userDataLoaded.wait_for(lock, std::chrono::seconds(15),
                                 [] { return userDataReady; });
}

void notify_user_data_ready() {
  {
    std::lock_guard<std::mutex> lock(userDataMutex);
    userDataReady = true;
  }
  userDataLoaded.notify_all();
}

bool original_cpu_supported() {
  // Both supported x86 images use AVX2 in their software AES table setup.
  // An AVX-capable CPU with AES-NI takes the hardware path instead.
  __builtin_cpu_init();
  if (!__builtin_cpu_supports("avx"))
    return false;
  return __builtin_cpu_supports("aes") || __builtin_cpu_supports("avx2");
}

bool address_is_in_mapped_image(const void *value) {
  const auto address = reinterpret_cast<uintptr_t>(value);
  for (const auto &[begin, end] : mapped_image_ranges)
    if (address >= begin && address < end)
      return true;
  return false;
}

void show_address(uintptr_t pc) {
  const bool original = std::any_of(
      mapped_image_ranges.begin(), mapped_image_ranges.end(),
      [pc](const auto &range) { return pc >= range.first && pc < range.second; });
  if (!original) {
    Dl_info library{};
    if (dladdr(reinterpret_cast<void *>(pc), &library) && library.dli_fname) {
      fprintf(stderr, "0x%lx %s %s +0x%lx\n", pc, library.dli_fname,
              library.dli_sname ? library.dli_sname : "?",
              pc - reinterpret_cast<uintptr_t>(
                       library.dli_saddr ? library.dli_saddr : library.dli_fbase));
    } else {
      fprintf(stderr, "0x%lx\n", pc);
    }
    return;
  }
  auto i =
      std::upper_bound(address_names.begin(), address_names.end(), pc,
                       [](uintptr_t v, const auto &r) { return v < r.first; });
  if (i != address_names.begin()) {
    --i;
    fprintf(stderr, "0x%lx %s +0x%lx\n", pc, i->second.c_str(), pc - i->first);
  } else {
    fprintf(stderr, "0x%lx\n", pc);
  }
}

void crash(int sig, siginfo_t *info, void *ctx) {
  auto uc = (ucontext_t *)ctx;
  fprintf(stderr, "FAULT signal=%d code=%d address=%p rip=", sig, info->si_code,
          info->si_addr);
  show_address(uc->uc_mcontext.gregs[REG_RIP]);
  fprintf(stderr, "REG rdi=%llx rsi=%llx rdx=%llx rax=%llx rbp=%llx rsp=%llx\n",
          (long long)uc->uc_mcontext.gregs[REG_RDI],
          (long long)uc->uc_mcontext.gregs[REG_RSI],
          (long long)uc->uc_mcontext.gregs[REG_RDX],
          (long long)uc->uc_mcontext.gregs[REG_RAX],
          (long long)uc->uc_mcontext.gregs[REG_RBP],
          (long long)uc->uc_mcontext.gregs[REG_RSP]);
  auto sp = (uintptr_t *)uc->uc_mcontext.gregs[REG_RSP];
  for (int i = 0; i < 12; ++i)
    for (const auto &[begin, end] : mapped_image_ranges)
      if (sp[i] >= begin && sp[i] < end)
        show_address(sp[i]);
  _exit(128 + sig);
}

void exception_callback(const char *s, unsigned len) {
  fprintf(stderr, "ENGINE_EXCEPTION %.*s\n", (int)len, s);
}

void engine_log(int level, const char *s) {
  if (s && strstr(s, "User hot word loaded"))
    notify_user_data_ready();
  if (!service_mode || getenv("WETYPE_HOST_DEBUG"))
    fprintf(stderr, "IME[%d] %s\n", level, s ? s : "(null)");
}

void add_dictionary(const std::string &path, uint32_t id, uint32_t version) {
  dictionaryPaths.push_back(path);
  dictionarySet.push_back(
      {nullptr, dictionaryPaths.back().c_str(), id, version});
}

bool configure_dictionaries() {
  NativeDictConfig config{dictionarySet.data(), uint32_t(dictionarySet.size()),
                          0, user_dictionary_path.c_str()};
  return ((bool (*)(const NativeDictConfig *))syms.at("_wxime_config_dict"))(
      &config);
}

size_t dictionary_count() { return dictionarySet.size(); }
