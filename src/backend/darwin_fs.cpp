#define _GNU_SOURCE 1
#include "darwin_shims.hpp"
#include <array>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <string>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace {

void convert_stat(const struct stat &s, DarwinStat *d) {
  memset(d, 0, sizeof(*d));
  d->dev = s.st_dev;
  d->mode = s.st_mode;
  d->nlink = s.st_nlink;
  d->ino = s.st_ino;
  d->uid = s.st_uid;
  d->gid = s.st_gid;
  d->rdev = s.st_rdev;
  d->atime = s.st_atim;
  d->mtime = s.st_mtim;
  d->ctime = s.st_ctim;
  d->size = s.st_size;
  d->blocks = s.st_blocks;
  d->blksize = s.st_blksize;
}

void convert_statfs(const struct statvfs &source, DarwinStatFs *target) {
  memset(target, 0, sizeof(*target));
  target->block_size = source.f_bsize;
  target->io_size = source.f_frsize;
  target->blocks = source.f_blocks;
  target->free_blocks = source.f_bfree;
  target->available_blocks = source.f_bavail;
  target->files = source.f_files;
  target->free_files = source.f_ffree;
  target->flags = source.f_flag;
  memcpy(target->type_name, "linux", 6);
}

int open_flags(int f) {
  int n = f & 3;
  const std::pair<int, int> m[] = {
      {4, O_NONBLOCK},       {8, O_APPEND},       {0x80, O_SYNC},
      {0x100, O_NOFOLLOW},   {0x200, O_CREAT},    {0x400, O_TRUNC},
      {0x800, O_EXCL},       {0x20000, O_NOCTTY}, {0x100000, O_DIRECTORY},
      {0x1000000, O_CLOEXEC}};
  int known = 3;
  for (auto [a, b] : m) {
    known |= a;
    if (f & a)
      n |= b;
  }
  if (f & ~known) {
    fprintf(stderr, "UNSUPPORTED open flags %x\n", f);
    errno = EINVAL;
    return -1;
  }
  return n;
}

std::mutex directoryReadMutex;

DarwinDirent *read_directory_entry(DIR *d) {
  auto e = readdir(d);
  if (!e)
    return nullptr;
  static thread_local DarwinDirent out{};
  out.ino = e->d_ino;
  out.seek = e->d_off;
  out.namlen = strlen(e->d_name);
  out.type = e->d_type;
  memcpy(out.name, e->d_name, out.namlen + 1);
  out.reclen = (21 + out.namlen + 1 + 3) & ~3;
  return &out;
}

struct DarwinFlock {
  int64_t start, len;
  int32_t pid;
  int16_t type, whence;
};

const char *libcpp_path_cstr(const void *path) {
  if (!path)
    return nullptr;
  const auto *bytes = static_cast<const unsigned char *>(path);
  if (bytes[0] & 1) {
    const char *value = nullptr;
    memcpy(&value, bytes + 16, sizeof(value));
    return value;
  }
  return reinterpret_cast<const char *>(bytes + 1);
}

void set_libcpp_error_code(void *errorCode, int value) {
  if (errorCode)
    memcpy(errorCode, &value, sizeof(value));
}

int copy_across_filesystems(const char *source, const char *target) {
  int input = open(source, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
  if (input < 0)
    return -1;
  struct stat sourceStatus {};
  if (fstat(input, &sourceStatus) || !S_ISREG(sourceStatus.st_mode)) {
    const int error = errno ? errno : EINVAL;
    close(input);
    errno = error;
    return -1;
  }
  std::string temporary = std::string(target) + ".wetypex.XXXXXX";
  std::vector<char> name(temporary.begin(), temporary.end());
  name.push_back(0);
  int output = mkstemp(name.data());
  if (output < 0) {
    const int error = errno;
    close(input);
    errno = error;
    return -1;
  }
  fcntl(output, F_SETFD, FD_CLOEXEC);
  fchmod(output, sourceStatus.st_mode & 0777);
  std::array<unsigned char, 131072> buffer{};
  int error = 0;
  while (!error) {
    ssize_t count = read(input, buffer.data(), buffer.size());
    if (!count)
      break;
    if (count < 0) {
      if (errno == EINTR)
        continue;
      error = errno;
      break;
    }
    ssize_t offset = 0;
    while (offset < count) {
      ssize_t written = write(output, buffer.data() + offset, count - offset);
      if (written > 0)
        offset += written;
      else if (written < 0 && errno == EINTR)
        continue;
      else {
        error = errno ? errno : EIO;
        break;
      }
    }
  }
  if (!error && fsync(output))
    error = errno;
  if (close(output) && !error)
    error = errno;
  close(input);
  if (!error && rename(name.data(), target))
    error = errno;
  if (!error && unlink(source))
    error = errno;
  if (error) {
    unlink(name.data());
    errno = error;
    return -1;
  }
  return 0;
}

} // namespace

extern "C" int shim_fstat(int fd, DarwinStat *d) {
  struct stat s;
  int r = fstat(fd, &s);
  if (!r)
    convert_stat(s, d);
  return r;
}
extern "C" int shim_stat(const char *p, DarwinStat *d) {
  struct stat s;
  int r = stat(p, &s);
  if (getenv("WETYPE_HOST_DEBUG"))
    fprintf(stderr, "DARWIN_STAT path=%s result=%d errno=%d\n", p, r, errno);
  if (!r)
    convert_stat(s, d);
  return r;
}
extern "C" int shim_lstat(const char *p, DarwinStat *d) {
  struct stat s;
  int r = lstat(p, &s);
  if (!r)
    convert_stat(s, d);
  return r;
}
extern "C" int shim_fstatfs(int fd, DarwinStatFs *target) {
  struct statvfs source;
  int result = fstatvfs(fd, &source);
  if (!result)
    convert_statfs(source, target);
  return result;
}
extern "C" int shim_statfs(const char *path, DarwinStatFs *target) {
  struct statvfs source;
  int result = statvfs(path, &source);
  if (!result)
    convert_statfs(source, target);
  return result;
}
extern "C" int shim_open(const char *p, int f, ...) {
  mode_t mode = 0;
  if (f & 0x200) {
    va_list a;
    va_start(a, f);
    mode = va_arg(a, int);
    va_end(a);
  }
  int flags = open_flags(f);
  if (flags < 0)
    return -1;
  int result = open(p, flags, mode);
  if (getenv("WETYPE_HOST_DEBUG"))
    fprintf(stderr,
            "DARWIN_OPEN path=%s flags=%x translated=%x mode=%o result=%d "
            "errno=%d\n",
            p, f, flags, unsigned(mode), result, errno);
  return result;
}
extern "C" DarwinDirent *shim_readdir(DIR *directory) {
  std::lock_guard<std::mutex> lock(directoryReadMutex);
  return read_directory_entry(directory);
}
extern "C" int shim_readdir_r(DIR *directory, DarwinDirent *entry,
                              DarwinDirent **result) {
  std::lock_guard<std::mutex> lock(directoryReadMutex);
  errno = 0;
  const auto *value = read_directory_entry(directory);
  if (!value) {
    *result = nullptr;
    return errno;
  }
  memcpy(entry, value, sizeof(*entry));
  *result = entry;
  return 0;
}
extern "C" int shim_fcntl(int fd, int cmd, ...) {
  va_list ap;
  va_start(ap, cmd);
  long arg = 0;
  if (cmd != 1 && cmd != 3)
    arg = va_arg(ap, long);
  va_end(ap);
  if (getenv("WETYPE_HOST_DEBUG"))
    fprintf(stderr, "DARWIN_FCNTL fd=%d command=%d argument=%ld\n", fd, cmd,
            arg);
  if (cmd == 7 || cmd == 8 || cmd == 9) {
    auto d = (DarwinFlock *)arg;
    struct flock f{};
    f.l_start = d->start;
    f.l_len = d->len;
    f.l_pid = d->pid;
    f.l_type = d->type == 1 ? F_RDLCK : d->type == 2 ? F_UNLCK : F_WRLCK;
    f.l_whence = d->whence;
    int r = fcntl(fd, cmd == 7 ? F_GETLK : cmd == 8 ? F_SETLK : F_SETLKW, &f);
    if (!r && cmd == 7) {
      d->type = f.l_type == F_RDLCK ? 1 : f.l_type == F_UNLCK ? 2 : 3;
      d->pid = f.l_pid;
      d->start = f.l_start;
      d->len = f.l_len;
    }
    return r;
  }
  if (cmd == 50) {
    char path[64];
    snprintf(path, sizeof(path), "/proc/self/fd/%d", fd);
    ssize_t n = readlink(path, (char *)arg, 1023);
    if (n < 0)
      return -1;
    ((char *)arg)[n] = 0;
    return 0;
  }
  if (cmd == 51)
    return fsync(fd);
  if (cmd == 67)
    return fcntl(fd, F_DUPFD_CLOEXEC, arg);
  if (cmd == 0 || cmd == 1 || cmd == 2)
    return fcntl(fd, cmd, arg);
  if (cmd == 4) {
    int flags = open_flags(arg);
    return flags < 0 ? -1 : fcntl(fd, F_SETFL, flags);
  }
  if (cmd == 3) {
    int f = fcntl(fd, F_GETFL);
    if (f < 0)
      return f;
    return (f & 3) | ((f & O_NONBLOCK) ? 4 : 0) | ((f & O_APPEND) ? 8 : 0);
  }
  fprintf(stderr, "UNSUPPORTED fcntl %d\n", cmd);
  errno = EINVAL;
  return -1;
}
extern "C" void *shim_mmap(void *p, size_t n, int prot, int flags, int fd,
                           off_t offset) {
  int native = flags & 0x13; // SHARED, PRIVATE, FIXED are equal.
  if (flags & 0x1000)
    native |= MAP_ANONYMOUS;
  if (flags & 0x40)
    native |= MAP_NORESERVE;
  if (flags & ~0x1053) {
    fprintf(stderr, "UNSUPPORTED mmap flags=%x\n", flags);
    errno = EINVAL;
    return MAP_FAILED;
  }
  return mmap(p, n, prot, native, fd, offset);
}
int shim_ioctl(int fd, unsigned long request, void *argument) {
  constexpr unsigned long DarwinFionbio = 0x8004667eUL;
  constexpr unsigned long DarwinFionread = 0x4004667fUL;
  unsigned long native = request;
  if (request == DarwinFionbio)
    native = FIONBIO;
  else if (request == DarwinFionread)
    native = FIONREAD;
  int result = ioctl(fd, native, argument);
  if (getenv("WETYPE_HOST_DEBUG"))
    fprintf(stderr,
            "DARWIN_IOCTL fd=%d request=%lx native=%lx result=%d errno=%d\n",
            fd, request, native, result, errno);
  if (result < 0)
    errno = darwin_errno(errno);
  return result;
}
void shim_filesystem_rename(const void *sourcePath, const void *targetPath,
                            void *errorCode) {
  const char *source = libcpp_path_cstr(sourcePath);
  const char *target = libcpp_path_cstr(targetPath);
  int result = -1;
  if (source && target)
    result = rename(source, target);
  if (result && errno == EXDEV)
    result = copy_across_filesystems(source, target);
  const int error = result ? (errno ? errno : EIO) : 0;
  set_libcpp_error_code(errorCode, error);
  if (getenv("WETYPE_HOST_DEBUG"))
    fprintf(stderr,
            "DARWIN_FILESYSTEM_RENAME source=%s target=%s result=%d errno=%d\n",
            source ? source : "(null)", target ? target : "(null)", result,
            error);
}
