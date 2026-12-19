#pragma once
#include <cstddef>
#include <cstdint>
#include <dirent.h>
#include <exception>
#include <poll.h>
#include <pthread.h>
#include <string>
#include <sys/socket.h>
#include <sys/uio.h>
#include <time.h>

struct SinCos {
  double sine, cosine;
};
struct SinCosFloat {
  float sine, cosine;
};

struct DarwinStat {
  int32_t dev;
  uint16_t mode, nlink;
  uint64_t ino;
  uint32_t uid, gid;
  int32_t rdev;
  uint32_t pad;
  timespec atime, mtime, ctime, birthtime;
  int64_t size, blocks;
  int32_t blksize;
  uint32_t flags, gen;
  int32_t spare;
  int64_t qspare[2];
};
static_assert(sizeof(DarwinStat) == 144);

struct DarwinStatFs {
  uint32_t block_size;
  int32_t io_size;
  uint64_t blocks, free_blocks, available_blocks, files, free_files;
  int32_t fsid[2];
  uint32_t owner, type, flags, subtype;
  char type_name[16];
  char mount_on[1024];
  char mount_from[1024];
  uint32_t extended_flags;
  uint32_t reserved[7];
};
static_assert(sizeof(DarwinStatFs) == 2168);

struct DarwinDirent {
  uint64_t ino, seek;
  uint16_t reclen, namlen;
  uint8_t type;
  char name[1024];
};

struct DarwinAddrInfo {
  int flags;
  int family;
  int socket_type;
  int protocol;
  socklen_t address_length;
  char *canonical_name;
  void *address;
  DarwinAddrInfo *next;
};
static_assert(sizeof(DarwinAddrInfo) == 48);

struct DarwinMessageHeader {
  void *name;
  socklen_t name_length;
  uint32_t name_padding;
  iovec *vectors;
  int vector_count;
  uint32_t vector_padding;
  void *control;
  socklen_t control_length;
  int flags;
};
static_assert(sizeof(DarwinMessageHeader) == 48);

// Shared rune locale table and runtime helpers
alignas(16) extern unsigned char default_rune_locale[4096];
extern void *sec_random_default;

void initialize_rune_locale();
void initialize_main_thread();
bool absent_platform_class(const std::string &name);
void *resolve_darwin_symbol(const std::string &name);
int darwin_errno(int value);
void forget_socket_state(int fd);

// Runtime / signal / ObjC / locale / memory / random / CF / time / TLV
extern "C" {
int shim_sigprocmask(int how, const uint32_t *mask, uint32_t *previous);
int shim_pthread_sigmask(int how, const uint32_t *mask, uint32_t *previous);
auto shim_signal(int number, void (*handler)(int)) -> void (*)(int);
void shim_objc_message_error(void *, const void *);
void shim_objc_message();
unsigned long shim_maskrune(int c, unsigned long mask);
int *shim_error();
int shim_toupper(int c);
int shim_tolower(int c);
void shim_pattern16(void *d, const void *p, size_t n);
void shim_bzero(void *p, size_t n);
int shim_atexit(void (*function)());
void *shim_dlsym(void *h, const char *n);
int shim_strerror_r(int error, char *buffer, size_t size);
int shim_sec_random_copy_bytes(void *, size_t size, unsigned char *output);
void shim_arc4random_buf(void *output, size_t size);
uint32_t shim_arc4random();
uint32_t shim_arc4random_uniform(uint32_t upper);
void shim_uuid_generate(unsigned char *output);
void shim_uuid_unparse(const unsigned char *value, char *output);
void *shim_malloc_zone_malloc(void *, size_t size);
void *shim_malloc_zone_calloc(void *, size_t count, size_t size);
void *shim_malloc_zone_valloc(void *, size_t size);
void shim_malloc_zone_free(void *, void *pointer);
void *shim_malloc_zone_realloc(void *, void *pointer, size_t size);
size_t shim_malloc_size(const void *pointer);
size_t shim_malloc_zone_size(void *, const void *pointer);
void shim_malloc_zone_destroy(void *);
void *shim_malloc_default_zone();
void *shim_malloc_create_zone(size_t, unsigned);
void shim_malloc_set_zone_name(void *, const char *);
void *shim_reallocf(void *pointer, size_t size);
void shim_free(void *value);
int shim_sysctlbyname(const char *name, void *old_value, size_t *old_size,
                      const void *, size_t);
long shim_sysconf(int name);
void *shim_timezone_default();
void *shim_timezone_name(void *p);
const char *shim_cf_string_ptr(void *p, uint32_t enc);
bool shim_cf_string_copy(void *p, char *out, long cap, uint32_t enc);
long shim_cf_string_length(void *p);
long shim_cf_string_max(long n, uint32_t enc);
void shim_cf_release(void *p);
void *shim_cf_retain(void *p);
double shim_cf_time();
void *shim_tlv_impl(void *d);
void shim_tlv();
void shim_chkstk();
int shim_tlv_atexit(void (*f)(void *), void *p);
}

void *shim_objc_pool_push();
void shim_objc_pool_pop(void *token);
void *shim_metal_device();
bool shim_apple_platform_available(uint32_t, const void *);
void *shim_objc_retain(void *object);
void shim_objc_release(void *object);
SinCos shim_sincos(double value);
SinCosFloat shim_sincosf(float value);
double shim_exp10(double exponent);
void shim_exception_copy(std::exception_ptr *out,
                         const std::exception_ptr *source) noexcept;
std::exception_ptr *shim_exception_assign(
    std::exception_ptr *out, const std::exception_ptr *source) noexcept;
void shim_exception_destroy(std::exception_ptr *value) noexcept;
int shim_clock_gettime(int clock, timespec *value);
int shim_clock_getres(int clock, timespec *value);
uint64_t shim_clock_gettime_nsec(int clock);

// Sync / pthread / dispatch
void shim_spin_lock(int32_t *lock);
bool shim_spin_trylock(int32_t *lock);
void shim_spin_unlock(int32_t *lock);
int32_t shim_atomic_add32(int32_t value, int32_t *target);
int64_t shim_atomic_add64(int64_t value, int64_t *target);
int32_t shim_atomic_increment32(int32_t *target);
int32_t shim_atomic_decrement32(int32_t *target);
int64_t shim_atomic_increment64(int64_t *target);
int64_t shim_atomic_decrement64(int64_t *target);
bool shim_atomic_compare32(int32_t old, int32_t next, int32_t *target);
bool shim_atomic_compare64(int64_t old, int64_t next, int64_t *target);
int shim_pthread_once(void *token, void (*initializer)());
void shim_dispatch_once(long *token, void *context,
                        void (*initializer)(void *));
void *shim_dispatch_semaphore_create(long value);
long shim_dispatch_semaphore_signal(void *value);
long shim_dispatch_semaphore_wait(void *value, uint64_t timeout);
void shim_dispatch_release(void *value);

extern "C" {
int shim_pthread_attr_init(void *value);
int shim_pthread_attr_destroy(void *value);
int shim_pthread_attr_setdetachstate(void *value, int state);
int shim_pthread_attr_setstacksize(void *value, size_t size);
int shim_pthread_create(pthread_t *thread, void *value,
                        void *(*start)(void *), void *argument);
int shim_rw_init(void *p, const void *a);
int shim_rw_rdlock(void *p);
int shim_rw_wrlock(void *p);
int shim_rw_tryrdlock(void *p);
int shim_rw_trywrlock(void *p);
int shim_rw_unlock(void *p);
int shim_rw_destroy(void *p);
int shim_mutex_init(void *p, const void *attr);
int shim_mutex_lock(void *p);
int shim_mutex_unlock(void *p);
int shim_mutex_trylock(void *p);
int shim_mutex_destroy(void *p);
int shim_cond_init(void *p, const void *a);
int shim_cond_signal(void *p);
int shim_cond_broadcast(void *p);
int shim_cond_wait(void *p, void *m);
int shim_cond_timedwait(void *p, void *m, const timespec *t);
int shim_cond_relative(void *p, void *m, const timespec *t);
int shim_cond_destroy(void *p);
void shim_cpp_cv_wait(void *p, void *lock);
void shim_cpp_cv_timed_wait(void *p, void *lock,
                            int64_t nanoseconds_since_epoch);
bool shim_cpp_mutex_try_lock(void *p);
void shim_promise_void_get_future(void *output, void *promise);
int shim_threadid(pthread_t t, uint64_t *out);
int shim_pthread_main_np();
}

// Filesystem / mmap / ioctl
extern "C" {
int shim_fstat(int fd, DarwinStat *d);
int shim_stat(const char *p, DarwinStat *d);
int shim_lstat(const char *p, DarwinStat *d);
int shim_fstatfs(int fd, DarwinStatFs *target);
int shim_statfs(const char *path, DarwinStatFs *target);
int shim_open(const char *p, int f, ...);
DarwinDirent *shim_readdir(DIR *directory);
int shim_readdir_r(DIR *directory, DarwinDirent *entry, DarwinDirent **result);
int shim_fcntl(int fd, int cmd, ...);
void *shim_mmap(void *p, size_t n, int prot, int flags, int fd, off_t offset);
}
int shim_ioctl(int fd, unsigned long request, void *argument);
void shim_filesystem_rename(const void *sourcePath, const void *targetPath,
                            void *errorCode);

// Networking / I/O
ssize_t shim_read(int fd, void *buffer, size_t size);
ssize_t shim_write(int fd, const void *buffer, size_t size);
ssize_t shim_writev(int fd, const iovec *vectors, int count);
int shim_poll(pollfd *fds, nfds_t count, int timeout);
int shim_close(int fd);
int shim_socket(int domain, int type, int protocol);
const char *shim_inet_ntop(int family, const void *source, char *destination,
                           socklen_t size);
int shim_inet_pton(int family, const char *source, void *destination);
int shim_getaddrinfo(const char *node, const char *service,
                     const DarwinAddrInfo *hints, DarwinAddrInfo **result);
void shim_freeaddrinfo(DarwinAddrInfo *value);
int shim_bind(int socket_fd, const void *address, socklen_t size);
int shim_connect(int socket_fd, const void *address, socklen_t size);
int shim_connectx();
int shim_getsockname(int socket_fd, void *address, socklen_t *size);
int shim_listen(int socket_fd, int backlog);
int shim_accept(int socket_fd, void *address, socklen_t *size);
ssize_t shim_send(int socket_fd, const void *buffer, size_t size, int flags);
ssize_t shim_sendto(int socket_fd, const void *buffer, size_t size, int flags,
                    const void *address, socklen_t address_size);
ssize_t shim_recvfrom(int socket_fd, void *buffer, size_t size, int flags,
                      void *address, socklen_t *address_size);
ssize_t shim_sendmsg(int socket_fd, const DarwinMessageHeader *message,
                     int flags);
ssize_t shim_recvmsg(int socket_fd, DarwinMessageHeader *message, int flags);
int shim_setsockopt(int socket_fd, int level, int option, const void *value,
                    socklen_t size);
int shim_getsockopt(int socket_fd, int level, int option, void *value,
                    socklen_t *size);
int shim_notify_register();
int shim_notify_cancel();
int shim_fd_overflow(int fd);
extern "C" int shim_sysctl(const int *name, unsigned name_length, void *,
                           size_t *old_size, const void *, size_t);
