#define _GNU_SOURCE 1
#include "darwin_shims.hpp"
#include "host_state.hpp"
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <map>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <set>
#include <sys/syscall.h>
#include <unistd.h>

namespace {

pthread_mutex_t registry_lock = PTHREAD_MUTEX_INITIALIZER;
std::map<void *, pthread_mutex_t *> mutexes;
std::map<void *, pthread_cond_t *> conditions;
std::map<void *, pthread_rwlock_t *> rwlocks;
std::map<void *, pthread_attr_t *> thread_attributes;

pthread_attr_t *thread_attribute_for(void *value) {
  auto found = thread_attributes.find(value);
  return found == thread_attributes.end() ? nullptr : found->second;
}

pthread_rwlock_t *rwlock_for(void *p) {
  pthread_mutex_lock(&registry_lock);
  auto &r = rwlocks[p];
  if (!r) {
    r = new pthread_rwlock_t;
    pthread_rwlock_init(r, nullptr);
  }
  pthread_mutex_unlock(&registry_lock);
  return r;
}

pthread_mutex_t *mutex_for(void *key) {
  pthread_mutex_lock(&registry_lock);
  auto &m = mutexes[key];
  if (!m) {
    m = new pthread_mutex_t;
    pthread_mutexattr_t attr;
    pthread_mutexattr_init(&attr);
    // Darwin recursive static initialization uses signature 0x32AAABA2.
    if (*(uint32_t *)key == 0x32aaaba2)
      pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(m, &attr);
    pthread_mutexattr_destroy(&attr);
  }
  pthread_mutex_unlock(&registry_lock);
  return m;
}

pthread_cond_t *condition_for(void *key) {
  pthread_mutex_lock(&registry_lock);
  auto &c = conditions[key];
  if (!c) {
    c = new pthread_cond_t;
    pthread_cond_init(c, nullptr);
  }
  pthread_mutex_unlock(&registry_lock);
  return c;
}

int darwin_pthread_result(int result) {
  // pthread functions return errno values directly. Darwin's ETIMEDOUT is 60,
  // while Linux uses 110; Abseil checks the numeric Darwin value.
  return result == ETIMEDOUT ? 60 : result;
}

struct DispatchSemaphore {
  sem_t value;
};
pthread_mutex_t dispatch_semaphore_lock = PTHREAD_MUTEX_INITIALIZER;
std::set<void *> dispatch_semaphores;
pthread_mutex_t once_lock = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t once_condition = PTHREAD_COND_INITIALIZER;
std::map<void *, int> once_states;
pthread_t host_main_thread{};
bool host_main_thread_initialized = false;

} // namespace

void initialize_main_thread() {
  host_main_thread = pthread_self();
  host_main_thread_initialized = true;
}

// --- Spinlocks & atomics ---
bool shim_spin_trylock(int32_t *lock) {
  int32_t expected = 0;
  return __atomic_compare_exchange_n(lock, &expected, 1, false,
                                      __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}
void shim_spin_lock(int32_t *lock) {
  while (!shim_spin_trylock(lock))
    sched_yield();
}
void shim_spin_unlock(int32_t *lock) {
  __atomic_store_n(lock, 0, __ATOMIC_RELEASE);
}
int32_t shim_atomic_add32(int32_t value, int32_t *target) {
  return __atomic_add_fetch(target, value, __ATOMIC_SEQ_CST);
}
int64_t shim_atomic_add64(int64_t value, int64_t *target) {
  return __atomic_add_fetch(target, value, __ATOMIC_SEQ_CST);
}
int32_t shim_atomic_increment32(int32_t *target) {
  return shim_atomic_add32(1, target);
}
int32_t shim_atomic_decrement32(int32_t *target) {
  return shim_atomic_add32(-1, target);
}
int64_t shim_atomic_increment64(int64_t *target) {
  return shim_atomic_add64(1, target);
}
int64_t shim_atomic_decrement64(int64_t *target) {
  return shim_atomic_add64(-1, target);
}
bool shim_atomic_compare32(int32_t old, int32_t next, int32_t *target) {
  return __atomic_compare_exchange_n(target, &old, next, false,
                                      __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}
bool shim_atomic_compare64(int64_t old, int64_t next, int64_t *target) {
  return __atomic_compare_exchange_n(target, &old, next, false,
                                      __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}

// --- pthread attributes & creation ---
extern "C" int shim_pthread_attr_init(void *value) {
  auto *attribute = new pthread_attr_t;
  int result = pthread_attr_init(attribute);
  if (result) {
    delete attribute;
    return result;
  }
  pthread_mutex_lock(&registry_lock);
  thread_attributes[value] = attribute;
  pthread_mutex_unlock(&registry_lock);
  return 0;
}
extern "C" int shim_pthread_attr_destroy(void *value) {
  pthread_mutex_lock(&registry_lock);
  auto *attribute = thread_attribute_for(value);
  if (attribute)
    thread_attributes.erase(value);
  pthread_mutex_unlock(&registry_lock);
  if (!attribute)
    return EINVAL;
  int result = pthread_attr_destroy(attribute);
  delete attribute;
  return result;
}
extern "C" int shim_pthread_attr_setdetachstate(void *value, int state) {
  pthread_mutex_lock(&registry_lock);
  auto *attribute = thread_attribute_for(value);
  int result = attribute ? pthread_attr_setdetachstate(
                               attribute, state == 2 ? PTHREAD_CREATE_DETACHED
                                                     : PTHREAD_CREATE_JOINABLE)
                         : EINVAL;
  pthread_mutex_unlock(&registry_lock);
  return result;
}
extern "C" int shim_pthread_attr_setstacksize(void *value, size_t size) {
  pthread_mutex_lock(&registry_lock);
  auto *attribute = thread_attribute_for(value);
  int result = attribute ? pthread_attr_setstacksize(attribute, size) : EINVAL;
  pthread_mutex_unlock(&registry_lock);
  return result;
}
extern "C" int shim_pthread_create(pthread_t *thread, void *value,
                                   void *(*start)(void *), void *argument) {
  pthread_mutex_lock(&registry_lock);
  auto *attribute = value ? thread_attribute_for(value) : nullptr;
  int result = pthread_create(thread, attribute, start, argument);
  pthread_mutex_unlock(&registry_lock);
  return result;
}

// --- rwlock ---
extern "C" int shim_rw_init(void *p, const void *a) {
  if (a) {
    errno = ENOTSUP;
    return ENOTSUP;
  }
  rwlock_for(p);
  return 0;
}
extern "C" int shim_rw_rdlock(void *p) {
  return pthread_rwlock_rdlock(rwlock_for(p));
}
extern "C" int shim_rw_wrlock(void *p) {
  return pthread_rwlock_wrlock(rwlock_for(p));
}
extern "C" int shim_rw_tryrdlock(void *p) {
  return pthread_rwlock_tryrdlock(rwlock_for(p));
}
extern "C" int shim_rw_trywrlock(void *p) {
  return pthread_rwlock_trywrlock(rwlock_for(p));
}
extern "C" int shim_rw_unlock(void *p) {
  return pthread_rwlock_unlock(rwlock_for(p));
}
extern "C" int shim_rw_destroy(void *p) {
  pthread_mutex_lock(&registry_lock);
  auto it = rwlocks.find(p);
  int r = 0;
  if (it != rwlocks.end()) {
    r = pthread_rwlock_destroy(it->second);
    if (!r) {
      delete it->second;
      rwlocks.erase(it);
    }
  }
  pthread_mutex_unlock(&registry_lock);
  return r;
}

// --- mutex ---
extern "C" int shim_mutex_init(void *p, const void *attr) {
  pthread_mutex_lock(&registry_lock);
  auto &mutex = mutexes[p];
  if (!mutex) {
    mutex = new pthread_mutex_t;
    pthread_mutexattr_t native_attr;
    pthread_mutexattr_init(&native_attr);
    if (attr)
      pthread_mutexattr_settype(&native_attr, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(mutex, &native_attr);
    pthread_mutexattr_destroy(&native_attr);
  }
  pthread_mutex_unlock(&registry_lock);
  return 0;
}
extern "C" int shim_mutex_lock(void *p) {
  return pthread_mutex_lock(mutex_for(p));
}
extern "C" int shim_mutex_unlock(void *p) {
  return pthread_mutex_unlock(mutex_for(p));
}
extern "C" int shim_mutex_trylock(void *p) {
  return pthread_mutex_trylock(mutex_for(p));
}
extern "C" int shim_mutex_destroy(void *p) {
  pthread_mutex_lock(&registry_lock);
  auto it = mutexes.find(p);
  int r = 0;
  if (it != mutexes.end()) {
    r = pthread_mutex_destroy(it->second);
    if (!r) {
      delete it->second;
      mutexes.erase(it);
    }
  }
  pthread_mutex_unlock(&registry_lock);
  return r;
}

// --- condition variables ---
extern "C" int shim_cond_init(void *p, const void *a) {
  if (a) {
    fputs("UNSUPPORTED cond attribute\n", stderr);
    _exit(86);
  }
  condition_for(p);
  return 0;
}
extern "C" int shim_cond_signal(void *p) {
  return pthread_cond_signal(condition_for(p));
}
extern "C" int shim_cond_broadcast(void *p) {
  return pthread_cond_broadcast(condition_for(p));
}
extern "C" int shim_cond_wait(void *p, void *m) {
  return pthread_cond_wait(condition_for(p), mutex_for(m));
}
extern "C" int shim_cond_timedwait(void *p, void *m, const timespec *t) {
  return darwin_pthread_result(
      pthread_cond_timedwait(condition_for(p), mutex_for(m), t));
}
extern "C" int shim_cond_relative(void *p, void *m, const timespec *t) {
  timespec abs;
  clock_gettime(CLOCK_REALTIME, &abs);
  abs.tv_sec += t->tv_sec;
  abs.tv_nsec += t->tv_nsec;
  if (abs.tv_nsec >= 1000000000) {
    abs.tv_nsec -= 1000000000;
    ++abs.tv_sec;
  }
  return shim_cond_timedwait(p, m, &abs);
}
extern "C" int shim_cond_destroy(void *p) {
  pthread_mutex_lock(&registry_lock);
  auto it = conditions.find(p);
  int r = 0;
  if (it != conditions.end()) {
    r = pthread_cond_destroy(it->second);
    if (!r) {
      delete it->second;
      conditions.erase(it);
    }
  }
  pthread_mutex_unlock(&registry_lock);
  return r;
}

// --- libc++ & threadid shims ---
extern "C" void shim_cpp_cv_wait(void *p, void *lock) {
  int r = shim_cond_wait(p, *(void **)lock);
  if (r)
    _exit(86);
}
extern "C" void shim_cpp_cv_timed_wait(void *p, void *lock,
                                       int64_t nanoseconds_since_epoch) {
  timespec deadline{};
  deadline.tv_sec = nanoseconds_since_epoch / 1000000000LL;
  deadline.tv_nsec = nanoseconds_since_epoch % 1000000000LL;
  int result = shim_cond_timedwait(p, *(void **)lock, &deadline);
  if (result && result != 60)
    _exit(86);
}
extern "C" bool shim_cpp_mutex_try_lock(void *p) {
  return shim_mutex_trylock(p) == 0;
}
extern "C" __attribute__((used, noinline)) void shim_promise_void_get_future(
    void *output, void *promise) {
  // Flurry constructs libc++'s __assoc_sub_state inline with Darwin's static
  // pthread signatures, then calls the dynamically imported get_future().
  // Linux libc++ operates on the embedded native pthread objects directly.
  // Convert those two fields before crossing that ABI boundary.
  auto *state = promise ? *static_cast<void **>(promise) : nullptr;
  if (state) {
    auto *bytes = static_cast<unsigned char *>(state);
    auto *mutex = reinterpret_cast<pthread_mutex_t *>(bytes + 0x18);
    auto *condition = reinterpret_cast<pthread_cond_t *>(bytes + 0x58);
    if (*reinterpret_cast<uint64_t *>(mutex) == 0x32aaaba7ULL) {
      memset(mutex, 0, sizeof(*mutex));
      pthread_mutex_init(mutex, nullptr);
    }
    if (*reinterpret_cast<uint64_t *>(condition) == 0x3cb0b1bbULL) {
      memset(condition, 0, sizeof(*condition));
      pthread_cond_init(condition, nullptr);
    }
  }
  using Original = void (*)(void *, void *);
  static Original original = [] {
    void *library = dlopen(active_libcxx_path.c_str(), RTLD_NOW | RTLD_NOLOAD);
    return reinterpret_cast<Original>(
        dlsym(library, "_ZNSt3__17promiseIvE10get_futureEv"));
  }();
  if (!original)
    _exit(86);
  original(output, promise);
}
extern "C" int shim_threadid(pthread_t t, uint64_t *out) {
  if (t && !pthread_equal(t, pthread_self()))
    return ENOTSUP;
  *out = syscall(SYS_gettid);
  return 0;
}
extern "C" int shim_pthread_main_np() {
  if (host_main_thread_initialized)
    return pthread_equal(pthread_self(), host_main_thread) ? 1 : 0;
  return syscall(SYS_gettid) == getpid() ? 1 : 0;
}

// --- once & dispatch semaphores ---
int shim_pthread_once(void *token, void (*initializer)()) {
  pthread_mutex_lock(&once_lock);
  auto [entry, inserted] = once_states.emplace(token, 1);
  if (!inserted) {
    while (entry->second == 1)
      pthread_cond_wait(&once_condition, &once_lock);
    pthread_mutex_unlock(&once_lock);
    return 0;
  }
  pthread_mutex_unlock(&once_lock);
  initializer();
  pthread_mutex_lock(&once_lock);
  once_states[token] = 2;
  pthread_cond_broadcast(&once_condition);
  pthread_mutex_unlock(&once_lock);
  return 0;
}
void shim_dispatch_once(long *token, void *context,
                        void (*initializer)(void *)) {
  if (__atomic_load_n(token, __ATOMIC_ACQUIRE) == -1L)
    return;
  pthread_mutex_lock(&once_lock);
  auto [entry, inserted] = once_states.emplace(token, 1);
  if (!inserted) {
    while (entry->second == 1)
      pthread_cond_wait(&once_condition, &once_lock);
    pthread_mutex_unlock(&once_lock);
    return;
  }
  pthread_mutex_unlock(&once_lock);
  initializer(context);
  pthread_mutex_lock(&once_lock);
  __atomic_store_n(token, -1L, __ATOMIC_RELEASE);
  once_states[token] = 2;
  pthread_cond_broadcast(&once_condition);
  pthread_mutex_unlock(&once_lock);
}
void *shim_dispatch_semaphore_create(long value) {
  auto *semaphore = new DispatchSemaphore;
  if (sem_init(&semaphore->value, 0, std::max(0L, value))) {
    delete semaphore;
    return nullptr;
  }
  pthread_mutex_lock(&dispatch_semaphore_lock);
  dispatch_semaphores.insert(semaphore);
  pthread_mutex_unlock(&dispatch_semaphore_lock);
  return semaphore;
}
long shim_dispatch_semaphore_signal(void *value) {
  return sem_post(&static_cast<DispatchSemaphore *>(value)->value);
}
long shim_dispatch_semaphore_wait(void *value, uint64_t timeout) {
  auto *semaphore = static_cast<DispatchSemaphore *>(value);
  int result = 0;
  if (timeout == UINT64_MAX) {
    do {
      result = sem_wait(&semaphore->value);
    } while (result && errno == EINTR);
  } else {
    timespec deadline{};
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_sec += timeout / 1000000000ULL;
    deadline.tv_nsec += timeout % 1000000000ULL;
    if (deadline.tv_nsec >= 1000000000L) {
      ++deadline.tv_sec;
      deadline.tv_nsec -= 1000000000L;
    }
    do {
      result = sem_timedwait(&semaphore->value, &deadline);
    } while (result && errno == EINTR);
  }
  return result == 0 ? 0 : 1;
}
void shim_dispatch_release(void *value) {
  // libdispatch uses dispatch_release for queues, groups and semaphores.  Only
  // semaphores are represented by a Linux object in this host; the other
  // objects are owned by the original module.  Treating every value as our
  // DispatchSemaphore corrupts its allocator during gRPC credential cleanup.
  pthread_mutex_lock(&dispatch_semaphore_lock);
  auto found = dispatch_semaphores.find(value);
  if (found == dispatch_semaphores.end()) {
    pthread_mutex_unlock(&dispatch_semaphore_lock);
    return;
  }
  dispatch_semaphores.erase(found);
  pthread_mutex_unlock(&dispatch_semaphore_lock);
  auto *semaphore = static_cast<DispatchSemaphore *>(value);
  sem_destroy(&semaphore->value);
  delete semaphore;
}
