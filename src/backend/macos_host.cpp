// Fixed-address Mach-O compatibility host for the pinned original core.
// Unknown dependencies abort; they never silently return success.
#define _GNU_SOURCE 1
#include "../common/json.hpp"
#include "business_services.hpp"
#include "darwin_shims.hpp"
#include "host_state.hpp"
#include "macho_loader.hpp"
#include "service.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <exception>
#include <filesystem>
#include <fstream>
#include <signal.h>
#include <sstream>
#include <string>
#include <unistd.h>

namespace {

int emit_network_info() {
  auto version = reinterpret_cast<const char *(*)()>(
      dlsym(RTLD_DEFAULT, "wcwss_bridge_curl_version"));
  auto provider = reinterpret_cast<const char *(*)()>(
      dlsym(RTLD_DEFAULT, "wcwss_bridge_curl_provider"));
  auto capabilities = reinterpret_cast<unsigned (*)()>(
      dlsym(RTLD_DEFAULT, "wcwss_bridge_capabilities"));
  if (!version || !provider || !capabilities)
    return 2;
  const auto flags = capabilities();
  auto report = wire::object();
  auto unicode = wire::object();
  wire::put(unicode.get(), "text", std::string(u8"中文🙂"));
  auto roundtrip = wire::parse(wire::dump(unicode.get()));
  const bool jsonReady = wire::str(roundtrip.get(), "text") == u8"中文🙂";
  wire::put(report.get(), "json_c_version", std::string(json_c_version()));
  wire::boolean(report.get(), "utf8_json", jsonReady);
  wire::put(report.get(), "libcurl_version", std::string(version()));
  wire::put(report.get(), "provider", std::string(provider()));
  wire::boolean(report.get(), "ws", flags & 1);
  wire::boolean(report.get(), "wss", flags & 2);
  wire::boolean(report.get(), "ipv6", flags & 4);
  const bool nativeInput = original_cpu_supported();
  wire::boolean(report.get(), "native_cpu_supported", nativeInput);
  wire::put(report.get(), "execution_provider", std::string("native"));
  wire::put(report.get(), "architecture", std::string("x86_64"));
  wire::boolean(report.get(), "execution_ready", nativeInput);
  wire::put(report.get(), "address_policy",
            std::string("happy-eyeballs-200ms-with-ipv4-retry"));
  puts(wire::dump(report.get()).c_str());
  return (flags & 3) == 3 && jsonReady ? 0 : 1;
}

bool load_runtime_version(const std::string &dir) {
  std::ifstream runtimeMetadata(dir + "/runtime.json");
  if (!runtimeMetadata)
    return true;
  std::string metadata(16385, '\0');
  runtimeMetadata.read(metadata.data(), metadata.size());
  metadata.resize(runtimeMetadata.gcount());
  const auto document = wire::parse(metadata);
  const auto version = wire::str(document.get(), "version");
  const auto build = version.rfind('.');
  if (metadata.size() > 16384 || version.empty() || version.size() > 64 ||
      build == std::string::npos || build == 0 ||
      build + 1 == version.size() ||
      std::count(version.begin(), version.end(), '.') != 3 ||
      version.find("..") != std::string::npos || version.front() == '.' ||
      !std::all_of(version.begin(), version.end(), [](char c) {
        return (c >= '0' && c <= '9') || c == '.';
      })) {
    fputs("invalid upstream runtime version metadata\n", stderr);
    return false;
  }
  upstream_app_version =
      version.substr(0, build) + "(" + version.substr(build + 1) + ")";
  return true;
}

void initialize_wxime() {
  alignas(16) unsigned char config[1024]{};
  const char *work = getenv("WETYPE_WORK_DIR");
  const std::string default_work = workspace_root + "/user";
  if (!work || !*work)
    work = default_work.c_str();
  memcpy(config + 0x18, &work, 8);
  void *logger = (void *)engine_log;
  memcpy(config, &logger, 8);
  config[8] = 1;
  auto setString = [&](size_t offset, const char *value) {
    memcpy(config + offset, &value, sizeof(value));
    *(uint32_t *)(config + offset + 8) = strlen(value);
  };
  setString(0x58, upstream_app_version.c_str());
  const char *device_name = getenv("WETYPE_DEVICE_MODEL");
  setString(0x68, device_name && *device_name ? device_name : "LINUX");
  setString(0x78, "15.2.0");
  *(uint32_t *)(config + 0x50) = 5; // observed original desktop platform config
  *(uint32_t *)(config + 0xc0) = 3; // observed package config
  void *callback = (void *)exception_callback;
  memcpy(config + 0x88, &callback, 8);
  fprintf(stderr, "CALL wxime_initialize config=%p\n", config);
  try {
    ((void (*)(void *))syms.at("_wxime_initialize"))(config);
  } catch (const std::exception &e) {
    fprintf(stderr, "INITIALIZE_EXCEPTION %s\n", e.what());
    _exit(87);
  }
  fprintf(stderr, "WXIME_INITIALIZE_RETURNED (not candidate proof)\n");
}

bool load_dictionaries(const std::string &dir) {
  std::ifstream dictfile(dir + "/dicts.txt");
  std::string line;
  while (std::getline(dictfile, line)) {
    std::istringstream s(line);
    uint32_t id, version;
    std::string name;
    s >> id >> version >> name;
    if (name.empty())
      continue;
    if (id == 524291 && name != "swbd86.bin")
      continue;
    add_dictionary(dir + "/resources/" + name, id, version);
  }
  fprintf(stderr, "CALL wxime_config_dict count=%zu\n", dictionary_count());
  bool loaded = configure_dictionaries();
  fprintf(stderr, "WXIME_CONFIG_DICT_RETURNED %d\n", loaded);
  return loaded;
}

void configure_initial_group_sync() {
  const auto groupId =
      strtoull(getenv("WETYPE_GROUP_ID") ? getenv("WETYPE_GROUP_ID") : "0",
               nullptr, 10);
  const auto functions = strtoull(getenv("WETYPE_GROUP_FUNCTIONS")
                                      ? getenv("WETYPE_GROUP_FUNCTIONS")
                                      : "0",
                                  nullptr, 10);
  const auto phraseVersion = strtoull(getenv("WETYPE_HOTWORD_VERSION")
                                          ? getenv("WETYPE_HOTWORD_VERSION")
                                          : "0",
                                      nullptr, 10);
  if (groupId) {
    configure_group_sync(groupId, functions, phraseVersion, 0);
    fprintf(stderr, "GROUP_SYNC_CONFIGURED group=%llu functions=%llu\n",
            groupId, functions);
  }
}

} // namespace

int main(int argc, char **argv) {
  if (argc != 3) {
    fprintf(stderr, "usage: host PREPARED_DIR MODE\n");
    return 2;
  }
  if (!strcmp(argv[2], "cpu-check"))
    return original_cpu_supported() ? 0 : 78;
  if (const char *workspace = getenv("WETYPE_WORKSPACE")) {
    std::error_code error;
    const auto path = std::filesystem::canonical(workspace, error);
    if (error || !path.is_absolute() || chdir(path.c_str())) {
      fputs("unable to enter the engine workspace\n", stderr);
      return 2;
    }
    workspace_root = path.string();
    user_dictionary_path = workspace_root + "/userDict";
  }
  const bool mappingOnly = !strcmp(argv[2], "version");
  service_mode = !strcmp(argv[2], "serve");
  if (!service_mode)
    alarm(15);
  initialize_rune_locale();
  initialize_main_thread();
  setvbuf(stderr, nullptr, _IONBF, 0);
  struct sigaction sa{};
  sa.sa_sigaction = crash;
  sa.sa_flags = SA_SIGINFO;
  sigaction(SIGSEGV, &sa, nullptr);
  sigaction(SIGBUS, &sa, nullptr);
  sigaction(SIGILL, &sa, nullptr);
  sigaction(SIGABRT, &sa, nullptr);

  const char *support = getenv("WETYPE_SUPPORT_DIR");
  std::string support_dir = support ? support : argv[1];
  const auto privateCxx = support_dir + "/abi/lib/libc++.so.1";
  if (access(privateCxx.c_str(), R_OK) == 0)
    active_libcxx_path = privateCxx;
  if (!dlopen(active_libcxx_path.c_str(), RTLD_NOW | RTLD_GLOBAL) ||
      !dlopen("libc++abi.so.1", RTLD_NOW | RTLD_GLOBAL)) {
    fputs(dlerror(), stderr);
    return 2;
  }
  auto localePath = support_dir + "/locale.so";
  if (access(localePath.c_str(), R_OK) != 0)
    localePath = support_dir + "/wetypex-locale.so";
  if (!mappingOnly && !dlopen(localePath.c_str(), RTLD_NOW | RTLD_GLOBAL)) {
    fputs(dlerror(), stderr);
    return 2;
  }
  if (!mappingOnly && !dlopen((support_dir + "/libkqueue.so").c_str(),
                              RTLD_NOW | RTLD_GLOBAL)) {
    fputs(dlerror(), stderr);
    return 2;
  }
  if (!mappingOnly && !dlopen((support_dir + "/wcwss_bridge.so").c_str(),
                              RTLD_NOW | RTLD_GLOBAL)) {
    fputs(dlerror(), stderr);
    return 2;
  }
  if (std::string(argv[2]) == "network-info")
    return emit_network_info();

  const std::string dir = argv[1], mode = argv[2];
  if (!load_runtime_version(dir))
    return 2;

  LoadedModuleData module;
  if (!load_macho_module(dir, module))
    return 2;

  size_t importCount = 0;
  unsigned unresolved = 0;
  if (!bind_imports(module.binds, importCount, unresolved))
    return 2;
  fprintf(stderr, "MAPPED imports=%zu unresolved=%u tls=%lu\n", importCount,
          unresolved,
          tls_images.empty() ? size_t(0)
                             : size_t(tls_images.back().end -
                                      tls_images.back().data));
  fprintf(stderr, "VERSION %s\n",
          ((const char *(*)())syms.at("_wxime_get_version"))());
  if (mode == "version")
    return 0;

  setup_unwind(module.unwinds);
  for (auto &[a, n] : address_names)
    if (n == "__ZN5wxime5utils26SetReportExceptionCallBackEPFvPKcjE")
      ((void (*)(void (*)(const char *, unsigned)))a)(exception_callback);

  if (!run_core_constructors(module.ctors, getenv("WETYPE_HOST_DEBUG")))
    return 2;
  if (mode == "business-service")
    business_service();

  initialize_wxime();
  if (mode == "serve" && getenv("WETYPE_NETWORK_LIVE"))
    network_login_service(false, false, false);
  if (!load_dictionaries(dir))
    _exit(88);
  if (mode == "validate") {
    if (!wait_user_data()) {
      fputs("original user dictionary loading did not complete\n", stderr);
      _exit(88);
    }
    _exit(0);
  }
  if (mode == "serve" && getenv("WETYPE_NETWORK_LIVE"))
    configure_initial_group_sync();
  if (mode == "serve") {
    service_loop();
    _exit(0);
  }
  fprintf(stderr, "Unsupported engine-host mode: %s\n", mode.c_str());
  return 64;
}
