#define _GNU_SOURCE 1
#include "darwin_shims.hpp"
#include "host_state.hpp"
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <malloc.h>
#include <string>
#include <sys/random.h>
#include <time.h>
#include <unistd.h>

namespace {

struct DarwinMallocZone {
  void *reserved1;
  void *reserved2;
  size_t (*size)(void *, const void *);
  void *(*malloc_fn)(void *, size_t);
  void *(*calloc_fn)(void *, size_t, size_t);
  void *(*valloc_fn)(void *, size_t);
  void (*free_fn)(void *, void *);
  void *(*realloc_fn)(void *, void *, size_t);
  void (*destroy_fn)(void *);
  const char *zone_name;
};

int sysctl_copy(const void *value, size_t size, void *old_value,
                size_t *old_size) {
  if (!old_size) {
    errno = EINVAL;
    return -1;
  }
  if (!old_value) {
    *old_size = size;
    return 0;
  }
  if (*old_size < size) {
    *old_size = size;
    errno = ENOMEM;
    return -1;
  }
  memcpy(old_value, value, size);
  *old_size = size;
  return 0;
}

clockid_t darwin_clock(int clock) {
  // Apple Libc include/_time.h and gen/clock_gettime.c use different IDs
  // from Linux. In particular, Darwin 8 is uptime, not REALTIME_ALARM.
  switch (clock) {
  case 0: return CLOCK_REALTIME;
  case 4: // MONOTONIC_RAW includes suspend on Darwin. Linux has no raw
  case 5: // suspend-inclusive clock; BOOTTIME preserves that monotonic timeline.
  case 6: return CLOCK_BOOTTIME;
  case 8:
  case 9: return CLOCK_MONOTONIC_RAW; // UPTIME_RAW and its approximate variant
  case 12: return CLOCK_PROCESS_CPUTIME_ID;
  case 16: return CLOCK_THREAD_CPUTIME_ID;
  default: return clockid_t(-1);
  }
}

int timezone_object;
std::string timezone_name;

} // namespace

void *sec_random_default = nullptr;

// --- Randomness & UUID ---
extern "C" int shim_sec_random_copy_bytes(void *, size_t size,
                                          unsigned char *output) {
  size_t offset = 0;
  while (offset < size) {
    ssize_t count = getrandom(output + offset, size - offset, 0);
    if (count < 0) {
      if (errno == EINTR)
        continue;
      return -1;
    }
    offset += static_cast<size_t>(count);
  }
  return 0;
}
extern "C" void shim_arc4random_buf(void *output, size_t size) {
  if (shim_sec_random_copy_bytes(nullptr, size,
                                 static_cast<unsigned char *>(output))) {
    fputs("secure randomness is unavailable\n", stderr);
    _exit(86);
  }
}
extern "C" uint32_t shim_arc4random() {
  uint32_t value;
  shim_arc4random_buf(&value, sizeof(value));
  return value;
}
extern "C" uint32_t shim_arc4random_uniform(uint32_t upper) {
  if (upper < 2)
    return 0;
  const uint32_t threshold = -upper % upper;
  uint32_t value;
  do {
    value = shim_arc4random();
  } while (value < threshold);
  return value % upper;
}
extern "C" void shim_uuid_generate(unsigned char *output) {
  if (!output)
    return;
  size_t offset = 0;
  while (offset < 16) {
    ssize_t count = getrandom(output + offset, 16 - offset, 0);
    if (count > 0)
      offset += size_t(count);
    else if (count < 0 && errno == EINTR)
      continue;
    else
      abort();
  }
  output[6] = (output[6] & 0x0f) | 0x40;
  output[8] = (output[8] & 0x3f) | 0x80;
}
extern "C" void shim_uuid_unparse(const unsigned char *value, char *output) {
  if (!value || !output)
    return;
  snprintf(output, 37,
           "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-"
           "%02x%02x%02x%02x%02x%02x",
           value[0], value[1], value[2], value[3], value[4], value[5], value[6],
           value[7], value[8], value[9], value[10], value[11], value[12],
           value[13], value[14], value[15]);
}

// --- Malloc zones ---
extern "C" void *shim_malloc_zone_malloc(void *, size_t size) {
  return malloc(size);
}
extern "C" void *shim_malloc_zone_calloc(void *, size_t count, size_t size) {
  return calloc(count, size);
}
extern "C" void *shim_malloc_zone_valloc(void *, size_t size) {
  void *result = nullptr;
  return posix_memalign(&result, 4096, size) ? nullptr : result;
}
extern "C" void shim_malloc_zone_free(void *, void *pointer) { free(pointer); }
extern "C" void *shim_malloc_zone_realloc(void *, void *pointer, size_t size) {
  return realloc(pointer, size);
}
extern "C" size_t shim_malloc_size(const void *pointer) {
  return pointer ? malloc_usable_size(const_cast<void *>(pointer)) : 0;
}
extern "C" size_t shim_malloc_zone_size(void *, const void *pointer) {
  return shim_malloc_size(pointer);
}
extern "C" void shim_malloc_zone_destroy(void *) {}
static DarwinMallocZone default_malloc_zone{nullptr,
                                            nullptr,
                                            shim_malloc_zone_size,
                                            shim_malloc_zone_malloc,
                                            shim_malloc_zone_calloc,
                                            shim_malloc_zone_valloc,
                                            shim_malloc_zone_free,
                                            shim_malloc_zone_realloc,
                                            shim_malloc_zone_destroy,
                                            "wetypex-slim"};
extern "C" void *shim_malloc_default_zone() { return &default_malloc_zone; }
extern "C" void *shim_malloc_create_zone(size_t, unsigned) {
  return &default_malloc_zone;
}
extern "C" void shim_malloc_set_zone_name(void *, const char *) {}
extern "C" void *shim_reallocf(void *pointer, size_t size) {
  void *result = realloc(pointer, size);
  if (!result && size)
    free(pointer);
  return result;
}
extern "C" void shim_free(void *value) {
  // Some bundled BoringSSL/OpenSSL compatibility objects are backed directly
  // by Mach-O __DATA and are accepted by Darwin's allocator cleanup path.  A
  // glibc free on those image addresses aborts.  They remain owned by the
  // mapped image and must live until the compatibility host exits.
  if (!value || address_is_in_mapped_image(value))
    return;
  free(value);
}

// --- sysctlbyname ---
extern "C" int shim_sysctlbyname(const char *name, void *old_value,
                                 size_t *old_size, const void *, size_t) {
  if (!name) {
    errno = EINVAL;
    return -1;
  }
  if (!strcmp(name, "hw.ncpu") || !strcmp(name, "hw.logicalcpu") ||
      !strcmp(name, "hw.logicalcpu_max") || !strcmp(name, "hw.physicalcpu") ||
      !strcmp(name, "hw.physicalcpu_max")) {
    int count = static_cast<int>(sysconf(_SC_NPROCESSORS_ONLN));
    if (count < 1)
      count = 1;
    return sysctl_copy(&count, sizeof(count), old_value, old_size);
  }
  if (!strcmp(name, "hw.memsize")) {
    uint64_t memory = static_cast<uint64_t>(sysconf(_SC_PHYS_PAGES)) *
                      static_cast<uint64_t>(sysconf(_SC_PAGESIZE));
    return sysctl_copy(&memory, sizeof(memory), old_value, old_size);
  }
  const char *text = nullptr;
  if (!strcmp(name, "hw.model")) {
    text = getenv("WETYPE_DEVICE_MODEL");
    if (!text || !*text)
      text = "LINUX";
  } else if (!strcmp(name, "hw.machine")) {
    text = "x86_64";
  } else if (!strcmp(name, "kern.osrelease")) {
    text = "24.2.0";
  } else if (!strcmp(name, "kern.osproductversion")) {
    text = "15.2";
  } else if (!strcmp(name, "machdep.cpu.brand_string")) {
    text = "Linux x86_64";
  }
  if (text)
    return sysctl_copy(text, strlen(text) + 1, old_value, old_size);
  fprintf(stderr, "UNSUPPORTED sysctlbyname %s\n", name);
  errno = ENOENT;
  return -1;
}

extern "C" long shim_sysconf(int name) {
  // Translate Darwin <sys/unistd.h> _SC_* identifiers to Linux values.
  switch (name) {
  case 3: return sysconf(_SC_CLK_TCK);
  case 5: return sysconf(_SC_OPEN_MAX);
  case 29: return sysconf(_SC_PAGESIZE);
  case 56: return sysconf(_SC_IOV_MAX);
  case 57: return sysconf(_SC_NPROCESSORS_CONF);
  case 58: return sysconf(_SC_NPROCESSORS_ONLN);
  case 70: return sysconf(_SC_GETGR_R_SIZE_MAX);
  case 71: return sysconf(_SC_GETPW_R_SIZE_MAX);
  case 72: return sysconf(_SC_HOST_NAME_MAX);
  case 91: return sysconf(_SC_THREAD_SAFE_FUNCTIONS);
  case 200: return sysconf(_SC_PHYS_PAGES);
  default:
    fprintf(stderr, "UNSUPPORTED sysconf %d\n", name);
    errno = EINVAL;
    return -1;
  }
}

// --- CoreFoundation timezone/string/time stubs ---
extern "C" void *shim_timezone_default() {
  const char *tz = getenv("TZ");
  timezone_name = (tz && *tz) ? tz : "Etc/UTC";
  return &timezone_object;
}
extern "C" void *shim_timezone_name(void *p) {
  if (p != &timezone_object)
    _exit(86);
  return &timezone_name;
}
extern "C" const char *shim_cf_string_ptr(void *p, uint32_t enc) {
  if (p != &timezone_name)
    _exit(86);
  if (enc != 0x08000100 && enc != 0x600)
    return nullptr;
  return timezone_name.c_str();
}
extern "C" bool shim_cf_string_copy(void *p, char *out, long cap,
                                    uint32_t enc) {
  auto s = shim_cf_string_ptr(p, enc);
  if (!s || cap <= (long)strlen(s))
    return false;
  strcpy(out, s);
  return true;
}
extern "C" long shim_cf_string_length(void *p) {
  if (p != &timezone_name)
    _exit(86);
  return timezone_name.size();
}
extern "C" long shim_cf_string_max(long n, uint32_t enc) {
  if (n < 0)
    return -1;
  if (enc == 0x08000100)
    return n <= INT64_MAX / 3 ? n * 3 : -1;
  if (enc == 0x600)
    return n;
  return -1;
}
extern "C" void shim_cf_release(void *p) {
  if (p != &timezone_object && p != &timezone_name) {
    fprintf(stderr, "UNSUPPORTED CFRelease object\n");
    _exit(86);
  }
}
extern "C" void *shim_cf_retain(void *p) {
  shim_cf_release(p);
  return p;
}
extern "C" double shim_cf_time() {
  timespec t;
  clock_gettime(CLOCK_REALTIME, &t);
  return t.tv_sec - 978307200.0 + t.tv_nsec / 1e9;
}

// --- Darwin clocks ---
int shim_clock_gettime(int clock, timespec *value) {
  const auto native = darwin_clock(clock);
  if (native == clockid_t(-1)) {
    errno = EINVAL;
    return -1;
  }
  return clock_gettime(native, value);
}
int shim_clock_getres(int clock, timespec *value) {
  const auto native = darwin_clock(clock);
  if (native == clockid_t(-1)) {
    errno = EINVAL;
    return -1;
  }
  return clock_getres(native, value);
}
uint64_t shim_clock_gettime_nsec(int clock) {
  timespec value{};
  if (shim_clock_gettime(clock, &value))
    return 0;
  return uint64_t(value.tv_sec) * 1000000000ULL + uint64_t(value.tv_nsec);
}
