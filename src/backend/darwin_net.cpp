#define _GNU_SOURCE 1
#include "darwin_shims.hpp"
#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <netdb.h>
#include <netinet/in.h>
#include <pthread.h>
#include <set>
#include <sys/select.h>
#include <unistd.h>
#include <vector>

namespace {

pthread_mutex_t socket_state_lock = PTHREAD_MUTEX_INITIALIZER;
std::set<int> no_sigpipe_sockets;

template <typename T> T translate_errno_result(T result) {
  if (result < 0)
    errno = darwin_errno(errno);
  return result;
}

int linux_socket_domain(int domain) {
  return domain == 30 ? AF_INET6 : domain;
}

socklen_t linux_sockaddr(const void *source, socklen_t source_size,
                         sockaddr_storage &destination) {
  memset(&destination, 0, sizeof(destination));
  if (!source || source_size < 2)
    return 0;
  const auto *bytes = static_cast<const unsigned char *>(source);
  const unsigned family = bytes[1];
  socklen_t size = std::min<socklen_t>(bytes[0] ? bytes[0] : source_size,
                                       sizeof(destination));
  memcpy(&destination, source, size);
  reinterpret_cast<sockaddr *>(&destination)->sa_family =
      linux_socket_domain(family);
  return size;
}

void darwin_sockaddr(const sockaddr_storage &source, socklen_t native_size,
                     void *destination, socklen_t *destination_size) {
  if (!destination_size)
    return;
  socklen_t size = std::min(*destination_size, native_size);
  if (destination && size) {
    memcpy(destination, &source, size);
    auto *bytes = static_cast<unsigned char *>(destination);
    bytes[0] = static_cast<unsigned char>(native_size);
    bytes[1] = source.ss_family == AF_INET6 ? 30 : source.ss_family;
  }
  *destination_size = native_size;
}

int linux_message_flags(int flags) {
  int translated = flags & ~(0x80 | 0x80000);
  if (flags & 0x80) // Darwin MSG_DONTWAIT
    translated |= MSG_DONTWAIT;
#ifdef MSG_CMSG_CLOEXEC
  if (flags & 0x80000)
    translated |= MSG_CMSG_CLOEXEC;
#endif
  return translated;
}

bool socket_uses_no_sigpipe(int socket_fd) {
  pthread_mutex_lock(&socket_state_lock);
  bool enabled = no_sigpipe_sockets.count(socket_fd);
  pthread_mutex_unlock(&socket_state_lock);
  return enabled;
}

int linux_socket_level(int level) {
  return level == 0xffff ? SOL_SOCKET : level;
}

int linux_socket_option(int level, int option) {
  if (level == 0xffff) {
    switch (option) {
    case 0x4: return SO_REUSEADDR;
    case 0x8: return SO_KEEPALIVE;
    case 0x10: return SO_DONTROUTE;
    case 0x20: return SO_BROADCAST;
    case 0x80: return SO_LINGER;
    case 0x100: return SO_OOBINLINE;
    case 0x200: return SO_REUSEPORT;
    case 0x1001: return SO_SNDBUF;
    case 0x1002: return SO_RCVBUF;
    case 0x1003: return SO_SNDLOWAT;
    case 0x1004: return SO_RCVLOWAT;
    case 0x1005: return SO_SNDTIMEO;
    case 0x1006: return SO_RCVTIMEO;
    case 0x1007: return SO_ERROR;
    case 0x1008: return SO_TYPE;
    case 0x1022: return -1; // SO_NOSIGPIPE; Linux uses MSG_NOSIGNAL.
    default: return option;
    }
  }
  if (level == IPPROTO_IPV6 && option == 27)
    return IPV6_V6ONLY;
  return option;
}

} // namespace

int darwin_errno(int value) {
  switch (value) {
  case EAGAIN: return 35;
  case EINPROGRESS: return 36;
  case EALREADY: return 37;
  case ENOTSOCK: return 38;
  case EDESTADDRREQ: return 39;
  case EMSGSIZE: return 40;
  case EPROTOTYPE: return 41;
  case ENOPROTOOPT: return 42;
  case EPROTONOSUPPORT: return 43;
  case ESOCKTNOSUPPORT: return 44;
  case ENOTSUP: return 45;
  case EAFNOSUPPORT: return 47;
  case EADDRINUSE: return 48;
  case EADDRNOTAVAIL: return 49;
  case ENETDOWN: return 50;
  case ENETUNREACH: return 51;
  case ENETRESET: return 52;
  case ECONNABORTED: return 53;
  case ECONNRESET: return 54;
  case ENOBUFS: return 55;
  case EISCONN: return 56;
  case ENOTCONN: return 57;
  case ESHUTDOWN: return 58;
  case ETIMEDOUT: return 60;
  case ECONNREFUSED: return 61;
  case ELOOP: return 62;
  case ENAMETOOLONG: return 63;
  case EHOSTUNREACH: return 65;
  case ENOTEMPTY: return 66;
  default: return value;
  }
}

void forget_socket_state(int fd) {
  pthread_mutex_lock(&socket_state_lock);
  no_sigpipe_sockets.erase(fd);
  pthread_mutex_unlock(&socket_state_lock);
}

// --- I/O ---
ssize_t shim_read(int fd, void *buffer, size_t size) {
  return translate_errno_result(read(fd, buffer, size));
}
ssize_t shim_write(int fd, const void *buffer, size_t size) {
  return translate_errno_result(write(fd, buffer, size));
}
ssize_t shim_writev(int fd, const iovec *vectors, int count) {
  return translate_errno_result(writev(fd, vectors, count));
}
int shim_poll(pollfd *fds, nfds_t count, int timeout) {
  return translate_errno_result(poll(fds, count, timeout));
}
int shim_close(int fd) {
  if (getenv("WETYPE_HOST_DEBUG"))
    fprintf(stderr, "DARWIN_CLOSE fd=%d caller=%p\n", fd,
            __builtin_return_address(0));
  forget_socket_state(fd);
  return close(fd);
}

// --- Sockets & DNS ---
int shim_socket(int domain, int type, int protocol) {
  int result = translate_errno_result(
      socket(linux_socket_domain(domain), type, protocol));
  if (getenv("WETYPE_HOST_DEBUG"))
    fprintf(stderr,
            "DARWIN_SOCKET domain=%d type=%d protocol=%d result=%d "
            "errno=%d\n",
            domain, type, protocol, result, errno);
  return result;
}
const char *shim_inet_ntop(int family, const void *source, char *destination,
                           socklen_t size) {
  return inet_ntop(linux_socket_domain(family), source, destination, size);
}
int shim_inet_pton(int family, const char *source, void *destination) {
  return inet_pton(linux_socket_domain(family), source, destination);
}
int shim_getaddrinfo(const char *node, const char *service,
                     const DarwinAddrInfo *hints, DarwinAddrInfo **result) {
  if (!result)
    return EAI_FAIL;
  addrinfo native_hints{};
  const addrinfo *native_hints_pointer = nullptr;
  if (hints) {
    native_hints.ai_flags = hints->flags;
    native_hints.ai_family = linux_socket_domain(hints->family);
    native_hints.ai_socktype = hints->socket_type;
    native_hints.ai_protocol = hints->protocol;
    native_hints_pointer = &native_hints;
  }
  addrinfo *native = nullptr;
  int status = getaddrinfo(node, service, native_hints_pointer, &native);
  if (status)
    return status;
  DarwinAddrInfo *head = nullptr, **tail = &head;
  for (auto *item = native; item; item = item->ai_next) {
    auto *copy = new DarwinAddrInfo{};
    copy->flags = item->ai_flags;
    copy->family = item->ai_family == AF_INET6 ? 30 : item->ai_family;
    copy->socket_type = item->ai_socktype;
    copy->protocol = item->ai_protocol;
    copy->address_length = item->ai_addrlen;
    if (item->ai_canonname)
      copy->canonical_name = strdup(item->ai_canonname);
    copy->address = calloc(1, item->ai_addrlen);
    if (copy->address) {
      memcpy(copy->address, item->ai_addr, item->ai_addrlen);
      auto *bytes = static_cast<unsigned char *>(copy->address);
      bytes[0] = static_cast<unsigned char>(item->ai_addrlen);
      bytes[1] = static_cast<unsigned char>(copy->family);
    }
    *tail = copy;
    tail = &copy->next;
  }
  freeaddrinfo(native);
  *result = head;
  if (getenv("WETYPE_HOST_DEBUG"))
    fprintf(stderr, "DARWIN_GETADDRINFO node=%s service=%s result=%p\n",
            node ? node : "", service ? service : "", (void *)head);
  return 0;
}
void shim_freeaddrinfo(DarwinAddrInfo *value) {
  while (value) {
    auto *next = value->next;
    free(value->canonical_name);
    free(value->address);
    delete value;
    value = next;
  }
}
int shim_bind(int socket_fd, const void *address, socklen_t size) {
  sockaddr_storage translated{};
  socklen_t translated_size = linux_sockaddr(address, size, translated);
  if (!translated_size) {
    errno = EINVAL;
    return -1;
  }
  int result = translate_errno_result(bind(
      socket_fd, reinterpret_cast<sockaddr *>(&translated), translated_size));
  if (getenv("WETYPE_HOST_DEBUG"))
    fprintf(stderr, "DARWIN_BIND fd=%d family=%d size=%u result=%d errno=%d\n",
            socket_fd, int(translated.ss_family), unsigned(translated_size),
            result, errno);
  return result;
}
int shim_connect(int socket_fd, const void *address, socklen_t size) {
  sockaddr_storage translated{};
  socklen_t translated_size = linux_sockaddr(address, size, translated);
  if (!translated_size) {
    errno = EINVAL;
    return -1;
  }
  return translate_errno_result(connect(
      socket_fd, reinterpret_cast<sockaddr *>(&translated), translated_size));
}
int shim_connectx() {
  errno = ENOTSUP;
  return -1;
}
int shim_getsockname(int socket_fd, void *address, socklen_t *size) {
  sockaddr_storage native{};
  socklen_t native_size = sizeof(native);
  int result = translate_errno_result(getsockname(
      socket_fd, reinterpret_cast<sockaddr *>(&native), &native_size));
  if (!result)
    darwin_sockaddr(native, native_size, address, size);
  if (getenv("WETYPE_HOST_DEBUG"))
    fprintf(stderr,
            "DARWIN_GETSOCKNAME fd=%d family=%d size=%u result=%d errno=%d\n",
            socket_fd, int(native.ss_family), unsigned(native_size), result,
            errno);
  return result;
}
int shim_listen(int socket_fd, int backlog) {
  int result = translate_errno_result(listen(socket_fd, backlog));
  if (getenv("WETYPE_HOST_DEBUG"))
    fprintf(stderr, "DARWIN_LISTEN fd=%d backlog=%d result=%d errno=%d\n",
            socket_fd, backlog, result, errno);
  return result;
}
int shim_accept(int socket_fd, void *address, socklen_t *size) {
  sockaddr_storage native{};
  socklen_t native_size = sizeof(native);
  int result = translate_errno_result(
      accept(socket_fd, reinterpret_cast<sockaddr *>(&native),
             address ? &native_size : nullptr));
  if (result >= 0 && address)
    darwin_sockaddr(native, native_size, address, size);
  return result;
}
ssize_t shim_send(int socket_fd, const void *buffer, size_t size, int flags) {
  int translated = linux_message_flags(flags);
  if (socket_uses_no_sigpipe(socket_fd))
    translated |= MSG_NOSIGNAL;
  return translate_errno_result(send(socket_fd, buffer, size, translated));
}
ssize_t shim_sendto(int socket_fd, const void *buffer, size_t size, int flags,
                    const void *address, socklen_t address_size) {
  sockaddr_storage translated_address{};
  socklen_t translated_size =
      address ? linux_sockaddr(address, address_size, translated_address) : 0;
  int translated_flags = linux_message_flags(flags);
  if (socket_uses_no_sigpipe(socket_fd))
    translated_flags |= MSG_NOSIGNAL;
  return translate_errno_result(sendto(
      socket_fd, buffer, size, translated_flags,
      address ? reinterpret_cast<sockaddr *>(&translated_address) : nullptr,
      translated_size));
}
ssize_t shim_recvfrom(int socket_fd, void *buffer, size_t size, int flags,
                      void *address, socklen_t *address_size) {
  sockaddr_storage native_address{};
  socklen_t native_size = sizeof(native_address);
  ssize_t result = translate_errno_result(recvfrom(
      socket_fd, buffer, size, linux_message_flags(flags),
      address ? reinterpret_cast<sockaddr *>(&native_address) : nullptr,
      address ? &native_size : nullptr));
  if (result >= 0 && address)
    darwin_sockaddr(native_address, native_size, address, address_size);
  return result;
}
ssize_t shim_sendmsg(int socket_fd, const DarwinMessageHeader *message,
                     int flags) {
  if (!message) {
    errno = EINVAL;
    return -1;
  }
  sockaddr_storage translated_address{};
  msghdr native{};
  if (message->name) {
    native.msg_namelen =
        linux_sockaddr(message->name, message->name_length, translated_address);
    native.msg_name = &translated_address;
  }
  native.msg_iov = message->vectors;
  native.msg_iovlen = std::max(0, message->vector_count);
  // TCP transfer frames do not carry ancillary data. Passing Darwin cmsghdr
  // bytes to Linux would be unsafe because its length field is wider.
  if (message->control_length) {
    errno = 22;
    return -1;
  }
  int translated_flags = linux_message_flags(flags);
  if (socket_uses_no_sigpipe(socket_fd))
    translated_flags |= MSG_NOSIGNAL;
  ssize_t result =
      translate_errno_result(sendmsg(socket_fd, &native, translated_flags));
  if (getenv("WETYPE_HOST_DEBUG"))
    fprintf(stderr,
            "DARWIN_SENDMSG fd=%d vectors=%d control=%u flags=%x result=%zd "
            "errno=%d\n",
            socket_fd, message->vector_count, message->control_length, flags,
            result, errno);
  return result;
}
ssize_t shim_recvmsg(int socket_fd, DarwinMessageHeader *message, int flags) {
  if (!message) {
    errno = EINVAL;
    return -1;
  }
  sockaddr_storage native_address{};
  msghdr native{};
  if (message->name) {
    native.msg_name = &native_address;
    native.msg_namelen = sizeof(native_address);
  }
  native.msg_iov = message->vectors;
  native.msg_iovlen = std::max(0, message->vector_count);
  std::vector<unsigned char> native_control;
  if (message->control && message->control_length) {
    native_control.resize(message->control_length + 32);
    native.msg_control = native_control.data();
    native.msg_controllen = native_control.size();
  }
  ssize_t result = translate_errno_result(
      recvmsg(socket_fd, &native, linux_message_flags(flags)));
  if (getenv("WETYPE_HOST_DEBUG"))
    fprintf(stderr,
            "DARWIN_RECVMSG fd=%d vectors=%d control=%u flags=%x result=%zd "
            "errno=%d\n",
            socket_fd, message->vector_count, message->control_length, flags,
            result, errno);
  if (result < 0)
    return result;
  if (message->name)
    darwin_sockaddr(native_address, native.msg_namelen, message->name,
                    &message->name_length);
  message->flags = native.msg_flags;
  // No ancillary messages are used by the gRPC TCP transport. Report no
  // Darwin control bytes rather than exposing Linux cmsghdr layout.
  message->control_length = 0;
  return result;
}
int shim_setsockopt(int socket_fd, int level, int option, const void *value,
                    socklen_t size) {
  int translated = linux_socket_option(level, option);
  if (translated < 0) {
    bool enabled =
        value && size >= sizeof(int) && *static_cast<const int *>(value);
    pthread_mutex_lock(&socket_state_lock);
    if (enabled)
      no_sigpipe_sockets.insert(socket_fd);
    else
      no_sigpipe_sockets.erase(socket_fd);
    pthread_mutex_unlock(&socket_state_lock);
    if (getenv("WETYPE_HOST_DEBUG"))
      fprintf(stderr, "DARWIN_SETSOCKOPT fd=%d SO_NOSIGPIPE=%d result=0\n",
              socket_fd, enabled);
    return 0;
  }
  int result = translate_errno_result(setsockopt(
      socket_fd, linux_socket_level(level), translated, value, size));
  if (getenv("WETYPE_HOST_DEBUG"))
    fprintf(stderr,
            "DARWIN_SETSOCKOPT fd=%d level=%d option=%d translated=%d/%d "
            "result=%d errno=%d\n",
            socket_fd, level, option, linux_socket_level(level), translated,
            result, errno);
  return result;
}
int shim_getsockopt(int socket_fd, int level, int option, void *value,
                    socklen_t *size) {
  int translated = linux_socket_option(level, option);
  if (translated < 0) {
    pthread_mutex_lock(&socket_state_lock);
    bool enabled = no_sigpipe_sockets.count(socket_fd);
    pthread_mutex_unlock(&socket_state_lock);
    if (value && size && *size >= sizeof(int)) {
      *static_cast<int *>(value) = enabled;
      *size = sizeof(int);
    }
    if (getenv("WETYPE_HOST_DEBUG"))
      fprintf(stderr, "DARWIN_GETSOCKOPT fd=%d SO_NOSIGPIPE=%d result=0\n",
              socket_fd, enabled);
    return 0;
  }
  int result = translate_errno_result(getsockopt(
      socket_fd, linux_socket_level(level), translated, value, size));
  if (getenv("WETYPE_HOST_DEBUG"))
    fprintf(stderr,
            "DARWIN_GETSOCKOPT fd=%d level=%d option=%d translated=%d/%d "
            "result=%d errno=%d\n",
            socket_fd, level, option, linux_socket_level(level), translated,
            result, errno);
  return result;
}
int shim_notify_register() { return ENOTSUP; }
int shim_notify_cancel() { return 0; }
int shim_fd_overflow(int fd) { return fd >= FD_SETSIZE; }
extern "C" int shim_sysctl(const int *name, unsigned name_length, void *,
                           size_t *old_size, const void *, size_t) {
  // WXP2P uses CTL_NET/PF_ROUTE queries only to discover the system's default
  // IPv4/IPv6 gateway. Linux exposes that information through netlink rather
  // than Darwin routing sysctl records. Reporting the optional route table as
  // unavailable makes the original library skip gateway-assisted direct
  // probing and continue with its fully supported relay path.
  if (getenv("WETYPE_HOST_DEBUG")) {
    fputs("DARWIN_SYSCTL mib=", stderr);
    for (unsigned i = 0; i < name_length; ++i)
      fprintf(stderr, "%s%d", i ? "," : "", name ? name[i] : -1);
    fputc('\n', stderr);
  }
  if (old_size)
    *old_size = 0;
  errno = ENOENT;
  return -1;
}
