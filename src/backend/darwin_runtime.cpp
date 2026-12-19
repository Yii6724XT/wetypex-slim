#define _GNU_SOURCE 1
#include "darwin_shims.hpp"
#include "host_state.hpp"
#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <dlfcn.h>
#include <map>
#include <memory>
#include <signal.h>
#include <unistd.h>
#include <vector>

namespace {

// Darwin sigset_t is four bytes. Passing it directly to Linux sigprocmask
// overwrites the caller's adjacent stack data, including the previous SIGILL
// handler saved by CryptoPP's CPU probe. Darwin also numbers both signals and
// SIG_BLOCK/UNBLOCK/SETMASK differently from Linux.
constexpr std::array<int, 32> darwin_signals = {
    0,       SIGHUP,  SIGINT,    SIGQUIT, SIGILL,   SIGTRAP, SIGABRT, 0,
    SIGFPE,  SIGKILL, SIGBUS,    SIGSEGV, SIGSYS,   SIGPIPE, SIGALRM, SIGTERM,
    SIGURG,  SIGSTOP, SIGTSTP,   SIGCONT, SIGCHLD,  SIGTTIN, SIGTTOU, SIGIO,
    SIGXCPU, SIGXFSZ, SIGVTALRM, SIGPROF, SIGWINCH, 0,       SIGUSR1, SIGUSR2};

sigset_t native_signal_mask(uint32_t mask) {
  sigset_t result;
  sigemptyset(&result);
  for (unsigned signal = 1; signal < darwin_signals.size(); ++signal)
    if ((mask & (uint32_t{1} << (signal - 1))) && darwin_signals[signal])
      sigaddset(&result, darwin_signals[signal]);
  return result;
}

uint32_t darwin_signal_mask(const sigset_t &mask) {
  uint32_t result = 0;
  for (unsigned signal = 1; signal < darwin_signals.size(); ++signal)
    if (darwin_signals[signal] &&
        sigismember(&mask, darwin_signals[signal]) == 1)
      result |= uint32_t{1} << (signal - 1);
  return result;
}

int change_signal_mask(int how, const uint32_t *mask, uint32_t *previous,
                       bool thread) {
  int operation = SIG_SETMASK;
  if (mask) {
    switch (how) {
    case 1: operation = SIG_BLOCK; break;
    case 2: operation = SIG_UNBLOCK; break;
    case 3: operation = SIG_SETMASK; break;
    default:
      if (!thread)
        errno = EINVAL;
      return thread ? EINVAL : -1;
    }
  }
  const sigset_t native = native_signal_mask(mask ? *mask : 0);
  sigset_t old;
  int result = thread ? pthread_sigmask(operation, mask ? &native : nullptr,
                                        previous ? &old : nullptr)
                      : sigprocmask(operation, mask ? &native : nullptr,
                                    previous ? &old : nullptr);
  if (!result && previous)
    *previous = darwin_signal_mask(old);
  return result;
}

uint32_t rune_mask(int c) {
  uint32_t r = 0;
  if (c >= 0 && c < 256) {
    if (isalpha(c)) r |= 0x100;
    if (iscntrl(c)) r |= 0x200;
    if (isdigit(c)) r |= 0x400;
    if (islower(c)) r |= 0x1000;
    if (ispunct(c)) r |= 0x2000;
    if (isspace(c)) r |= 0x4000;
    if (isupper(c)) r |= 0x8000;
    if (isxdigit(c)) r |= 0x10000;
    if (isblank(c)) r |= 0x20000;
    if (isprint(c)) r |= 0x40000;
  }
  return r;
}

thread_local std::vector<std::unique_ptr<unsigned char>> emptyObjcPools;

} // namespace

alignas(16) unsigned char default_rune_locale[4096];

// --- Signal shims ---
extern "C" int shim_sigprocmask(int how, const uint32_t *mask,
                                uint32_t *previous) {
  return change_signal_mask(how, mask, previous, false);
}
extern "C" int shim_pthread_sigmask(int how, const uint32_t *mask,
                                    uint32_t *previous) {
  return change_signal_mask(how, mask, previous, true);
}
extern "C" auto shim_signal(int number, void (*handler)(int)) -> void (*)(int) {
  // CryptoPP restores the handler returned by signal(). Our handler needs the
  // siginfo/ucontext arguments, so restoring it must also restore SA_SIGINFO.
  if (handler != reinterpret_cast<void (*)(int)>(crash))
    return signal(number, handler);
  struct sigaction action{}, previous{};
  action.sa_sigaction = crash;
  action.sa_flags = SA_SIGINFO;
  sigemptyset(&action.sa_mask);
  if (sigaction(number, &action, &previous))
    return SIG_ERR;
  return previous.sa_handler;
}

// --- Objective-C nil-safe stubs ---
void *shim_objc_pool_push() {
  emptyObjcPools.push_back(std::make_unique<unsigned char>(0));
  return emptyObjcPools.back().get();
}
void shim_objc_pool_pop(void *token) {
  if (emptyObjcPools.empty() || emptyObjcPools.back().get() != token) {
    fputs("invalid Objective-C autorelease pool token\n", stderr);
    _exit(86);
  }
  emptyObjcPools.pop_back();
}
void *shim_metal_device() { return nullptr; }
bool shim_apple_platform_available(uint32_t, const void *) { return false; }
void *shim_objc_retain(void *object) {
  if (object) {
    fputs("unsupported non-null Objective-C object ownership\n", stderr);
    _exit(85);
  }
  return nullptr;
}
void shim_objc_release(void *object) { (void)shim_objc_retain(object); }
extern "C" __attribute__((used, noinline)) void shim_objc_message_error(
    void *, const void *) {
  fputs("unsupported Objective-C object message\n", stderr);
  _exit(85);
}
asm(".text\n.global shim_objc_message\nshim_objc_message:\n"
    "test %rdi, %rdi\njnz shim_objc_message_error\nxor %eax, %eax\nxor %edx, %edx\n"
    "pxor %xmm0, %xmm0\npxor %xmm1, %xmm1\nret\n");
bool absent_platform_class(const std::string &name) {
  return name == "_OBJC_CLASS_$_NSOpenGLPixelFormat" ||
         name == "_OBJC_CLASS_$_NSOpenGLContext";
}

// --- Math / locale / C helpers ---
SinCos shim_sincos(double value) { return {std::sin(value), std::cos(value)}; }
SinCosFloat shim_sincosf(float value) {
  return {std::sin(value), std::cos(value)};
}
double shim_exp10(double exponent) { return std::pow(10.0, exponent); }
extern "C" unsigned long shim_maskrune(int c, unsigned long mask) {
  return rune_mask(c) & mask;
}
void initialize_rune_locale() {
  memcpy(default_rune_locale, "RuneMagA", 8);
  memcpy(default_rune_locale + 8, "UTF-8", 6);
  *(int32_t *)(default_rune_locale + 56) = -1;
  for (int c = 0; c < 256; c++) {
    *(uint32_t *)(default_rune_locale + 60 + c * 4) = rune_mask(c);
    *(int32_t *)(default_rune_locale + 1084 + c * 4) = tolower(c);
    *(int32_t *)(default_rune_locale + 2108 + c * 4) = toupper(c);
  }
}
extern "C" int *shim_error() { return &errno; }
extern "C" int shim_toupper(int c) {
  return c >= -1 && c <= 255 ? toupper(c) : towupper(c);
}
extern "C" int shim_tolower(int c) {
  return c >= -1 && c <= 255 ? tolower(c) : towlower(c);
}
extern "C" void shim_pattern16(void *d, const void *p, size_t n) {
  unsigned char pattern[16];
  memcpy(pattern, p, 16);
  auto q = (unsigned char *)d;
  while (n) {
    size_t part = std::min(n, size_t(16));
    memcpy(q, pattern, part);
    q += part;
    n -= part;
  }
}
extern "C" void shim_bzero(void *p, size_t n) { memset(p, 0, n); }
extern "C" int shim_atexit(void (*function)()) { return atexit(function); }
extern "C" void *shim_dlsym(void *h, const char *n) {
  if (h == (void *)-1 || h == (void *)-2 || h == (void *)-3 || h == (void *)-5)
    h = RTLD_DEFAULT;
  return dlsym(h, n);
}
extern "C" int shim_strerror_r(int error, char *buffer, size_t size) {
  const char *message = strerror(error);
  if (!buffer || !size)
    return ERANGE;
  size_t length = strlen(message);
  if (length >= size) {
    memcpy(buffer, message, size - 1);
    buffer[size - 1] = 0;
    return ERANGE;
  }
  memcpy(buffer, message, length + 1);
  return 0;
}

// --- C++ exception_ptr bridge ---
static_assert(sizeof(std::exception_ptr) == sizeof(void *));
void shim_exception_copy(std::exception_ptr *out,
                         const std::exception_ptr *source) noexcept {
  new (out) std::exception_ptr(*source);
}
std::exception_ptr *shim_exception_assign(
    std::exception_ptr *out, const std::exception_ptr *source) noexcept {
  *out = *source;
  return out;
}
void shim_exception_destroy(std::exception_ptr *value) noexcept {
  std::destroy_at(value);
}

// --- Darwin TLV & stack probe ---
extern "C" __attribute__((used, noinline)) void *shim_tlv_impl(void *d) {
  struct Desc {
    void *p;
    uintptr_t key, off;
  };
  auto desc = (Desc *)d;
  static thread_local std::map<uintptr_t, std::unique_ptr<unsigned char[]>> blocks;
  const auto descriptor = reinterpret_cast<uintptr_t>(d);
  for (const auto &image : tls_images) {
    if (descriptor < image.descriptors ||
        descriptor - image.descriptors >= image.descriptorBytes)
      continue;
    const size_t total = image.end - image.data;
    if (desc->off >= total)
      break;
    auto &block = blocks[image.descriptors];
    if (!block) {
      block = std::make_unique<unsigned char[]>(total);
      if (image.dataBytes)
        memcpy(block.get(), reinterpret_cast<void *>(image.data), image.dataBytes);
    }
    return block.get() + desc->off;
  }
  fputs("BAD TLV descriptor or offset\n", stderr);
  _exit(86);
}
asm(".text\n.global shim_chkstk\nshim_chkstk:\npush %rcx\npush %rax\nlea "
    "24(%rsp),%rcx\n"
    "cmp $4096,%rax\njb 2f\n1: sub $4096,%rcx\ntestb $0,(%rcx)\nsub "
    "$4096,%rax\ncmp $4096,%rax\njae 1b\n"
    "2: sub %rax,%rcx\ntestb $0,(%rcx)\npop %rax\npop %rcx\nret\n");
asm(".text\n.global shim_tlv\nshim_tlv:\n"
    "push %rdi\npush %rsi\npush %rdx\npush %rcx\npush %r8\npush %r9\npush "
    "%r10\npush %r11\n"
    "sub $264,%rsp\nmovdqu %xmm0,0(%rsp)\nmovdqu %xmm1,16(%rsp)\nmovdqu "
    "%xmm2,32(%rsp)\nmovdqu %xmm3,48(%rsp)\n"
    "movdqu %xmm4,64(%rsp)\nmovdqu %xmm5,80(%rsp)\nmovdqu "
    "%xmm6,96(%rsp)\nmovdqu %xmm7,112(%rsp)\n"
    "movdqu %xmm8,128(%rsp)\nmovdqu %xmm9,144(%rsp)\nmovdqu "
    "%xmm10,160(%rsp)\nmovdqu %xmm11,176(%rsp)\n"
    "movdqu %xmm12,192(%rsp)\nmovdqu %xmm13,208(%rsp)\nmovdqu "
    "%xmm14,224(%rsp)\nmovdqu %xmm15,240(%rsp)\ncall shim_tlv_impl\n"
    "movdqu 0(%rsp),%xmm0\nmovdqu 16(%rsp),%xmm1\nmovdqu "
    "32(%rsp),%xmm2\nmovdqu 48(%rsp),%xmm3\n"
    "movdqu 64(%rsp),%xmm4\nmovdqu 80(%rsp),%xmm5\nmovdqu "
    "96(%rsp),%xmm6\nmovdqu 112(%rsp),%xmm7\n"
    "movdqu 128(%rsp),%xmm8\nmovdqu 144(%rsp),%xmm9\nmovdqu "
    "160(%rsp),%xmm10\nmovdqu 176(%rsp),%xmm11\n"
    "movdqu 192(%rsp),%xmm12\nmovdqu 208(%rsp),%xmm13\nmovdqu "
    "224(%rsp),%xmm14\nmovdqu 240(%rsp),%xmm15\n"
    "add $264,%rsp\npop %r11\npop %r10\npop %r9\npop %r8\npop %rcx\npop "
    "%rdx\npop %rsi\npop %rdi\nret\n");
extern "C" int __cxa_thread_atexit_impl(void (*)(void *), void *, void *);
extern "C" int shim_tlv_atexit(void (*f)(void *), void *p) {
  return __cxa_thread_atexit_impl(f, p, (void *)&stack_guard);
}
