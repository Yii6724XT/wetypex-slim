#define _GNU_SOURCE 1
#include "macho_loader.hpp"
#include "darwin_shims.hpp"
#include "host_state.hpp"
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <fcntl.h>
#include <fstream>
#include <map>
#include <sstream>
#include <sys/mman.h>
#include <unistd.h>

namespace {

unsigned char *trap_arena = nullptr;
size_t trap_offset = 0;

unsigned char *trampoline() {
  if (!trap_arena) {
    trap_arena = (unsigned char *)mmap(nullptr, 1048576, PROT_READ | PROT_WRITE,
                                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (trap_arena == MAP_FAILED)
      _exit(92);
  }
  if (trap_offset + 32 > 1048576)
    _exit(92);
  auto code = trap_arena + trap_offset;
  trap_offset += 32;
  return code;
}

void *trap(const std::string &n) {
  auto code = trampoline();
  char *name = strdup(n.c_str());
  code[0] = 0x48;
  code[1] = 0xbf;
  memcpy(code + 2, &name, 8);
  void *fn = (void *)&missing_symbol;
  code[10] = 0x48;
  code[11] = 0xb8;
  memcpy(code + 12, &fn, 8);
  code[20] = 0xff;
  code[21] = 0xe0;
  __builtin___clear_cache(reinterpret_cast<char *>(code),
                         reinterpret_cast<char *>(code + 32));
  return code;
}

std::vector<unsigned char> ehframe;

void emit32(std::vector<unsigned char> &b, uint32_t n) {
  for (int i = 0; i < 4; i++)
    b.push_back(n >> (8 * i));
}

void emit64(std::vector<unsigned char> &b, uint64_t n) {
  for (int i = 0; i < 8; i++)
    b.push_back(n >> (8 * i));
}

void uleb(std::vector<unsigned char> &b, uint64_t n) {
  do {
    unsigned char c = n & 127;
    n >>= 7;
    b.push_back(c | (n ? 128 : 0));
  } while (n);
}

void record(std::vector<unsigned char> &b) {
  while (b.size() % 8 != 4)
    b.push_back(0);
  emit32(ehframe, b.size());
  ehframe.insert(ehframe.end(), b.begin(), b.end());
}

} // namespace

extern "C" void missing_symbol(const char *n) {
  fprintf(stderr, "UNIMPLEMENTED %s\n", n);
  show_address(reinterpret_cast<uintptr_t>(__builtin_return_address(0)));
  _exit(85);
}

bool load_macho_module(const std::string &moduleDir, LoadedModuleData &out) {
  std::string line;
  DarwinTLSImage tls;
  std::ifstream symbols(moduleDir + "/symbols.txt");
  while (std::getline(symbols, line)) {
    std::istringstream stream(line);
    uintptr_t address;
    std::string name;
    stream >> std::hex >> address >> name;
    if (!name.empty())
      address_names.emplace_back(address, name);
  }
  std::ifstream manifest(moduleDir + "/manifest.txt");
  int module = open((moduleDir + "/image.macho").c_str(), O_RDONLY);
  if (module < 0)
    return false;
  uint32_t moduleHeader[8]{};
  constexpr uint32_t hostCpu = 0x01000007;
  if (pread(module, moduleHeader, sizeof(moduleHeader), 0) !=
          ssize_t(sizeof(moduleHeader)) ||
      moduleHeader[0] != 0xfeedfacf || moduleHeader[1] != hostCpu) {
    fputs("runtime architecture does not match this host\n", stderr);
    close(module);
    return false;
  }
  // Darwin segments are 16 KiB aligned on ARM64. Some Linux kernels use
  // 64 KiB pages, where adjacent segments can share one native page and a
  // file mapping cannot represent their independent offsets. Copy that
  // image once and combine protections only on the shared boundary pages.
  const size_t page = size_t(sysconf(_SC_PAGESIZE));
  bool copiedImage = false;
  if (page > 4096) {
    struct Segment {
      uintptr_t address, size, offset, length;
      int protection;
    };
    std::vector<Segment> segments;
    std::string row;
    uintptr_t first = UINTPTR_MAX, last = 0;
    while (std::getline(manifest, row)) {
      std::istringstream input(row);
      std::string tag, name;
      Segment segment{};
      input >> tag;
      if (tag != "SEG")
        continue;
      input >> std::hex >> segment.address >> segment.size >> segment.offset >>
          segment.length >> std::dec >> segment.protection >> name;
      if (name == "__LINKEDIT")
        continue;
      if (segment.address % page || segment.offset % page ||
          segment.length % page)
        copiedImage = true;
      first = std::min(first, segment.address & ~(page - 1));
      last = std::max(last,
                      (segment.address + segment.size + page - 1) & ~(page - 1));
      segments.push_back(segment);
    }
    manifest.clear();
    manifest.seekg(0);
    if (copiedImage) {
      if (last <= first || last - first > 1024ULL * 1024 * 1024) {
        close(module);
        return false;
      }
      void *image =
          mmap(reinterpret_cast<void *>(first), last - first,
               PROT_READ | PROT_WRITE,
               MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
      if (image == MAP_FAILED) {
        perror("map image on native pages");
        close(module);
        return false;
      }
      mapped_image_ranges.emplace_back(first, last);
      std::vector<int> protections((last - first) / page, PROT_NONE);
      for (const auto &segment : segments) {
        size_t done = 0;
        while (done < segment.length) {
          ssize_t n = pread(module,
                            reinterpret_cast<void *>(segment.address + done),
                            segment.length - done, segment.offset + done);
          if (n < 0 && errno == EINTR)
            continue;
          if (n <= 0) {
            close(module);
            return false;
          }
          done += size_t(n);
        }
        const int flags = (segment.protection & 4) ? PROT_READ | PROT_EXEC
                                                   : PROT_READ | PROT_WRITE;
        const auto end =
            (segment.address + segment.size + page - 1) & ~(page - 1);
        for (auto address = segment.address & ~(page - 1); address < end;
             address += page)
          protections[(address - first) / page] |= flags;
      }
      for (size_t start = 0, end; start < protections.size(); start = end) {
        for (end = start + 1;
             end < protections.size() && protections[end] == protections[start];
             ++end) {
        }
        if (mprotect(reinterpret_cast<void *>(first + start * page),
                     (end - start) * page, protections[start])) {
          close(module);
          return false;
        }
      }
    }
  }
  while (std::getline(manifest, line)) {
    std::istringstream stream(line);
    std::string type;
    stream >> type;
    if (type == "SEG") {
      if (copiedImage)
        continue;
      uintptr_t address, size, offset, length;
      int protection;
      std::string name;
      stream >> std::hex >> address >> size >> offset >> length >> std::dec >>
          protection >> name;
      size = (size + 4095) & ~4095ULL;
      if (name == "__LINKEDIT")
        continue;
      void *mapping =
          mmap(reinterpret_cast<void *>(address), size, PROT_READ | PROT_WRITE,
               MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
      if (mapping == MAP_FAILED) {
        perror("map segment");
        close(module);
        return false;
      }
      mapped_image_ranges.emplace_back(address, address + size);
      if (length) {
        if (length % 4096 || offset % 4096) {
          fputs("unsupported segment alignment\n", stderr);
          close(module);
          return false;
        }
        int nativeProtection =
            (protection & 4) ? PROT_READ | PROT_EXEC : PROT_READ | PROT_WRITE;
        if (mmap(mapping, length, nativeProtection, MAP_PRIVATE | MAP_FIXED,
                 module, offset) == MAP_FAILED) {
          perror("map file segment");
          close(module);
          return false;
        }
      }
    } else if (type == "BIND") {
      out.binds.push_back(line);
    } else if (type == "REBASE") {
      uintptr_t address, slide;
      stream >> std::hex >> address >> slide;
      *reinterpret_cast<uintptr_t *>(address) += slide;
    } else if (type == "OWN") {
      uintptr_t address, value;
      long addend;
      stream >> std::hex >> address >> value >> std::dec >> addend;
      *reinterpret_cast<uintptr_t *>(address) = value + addend;
    } else if (type == "UNWIND") {
      out.unwinds.push_back(line);
    } else if (type == "SYM") {
      uintptr_t address;
      std::string name;
      stream >> std::hex >> address >> name;
      syms[name] = address;
    } else if (type == "CTOR") {
      uintptr_t address;
      std::string name;
      stream >> std::hex >> address >> name;
      out.ctors.emplace_back(address, name);
    } else if (type == "SECTION") {
      uintptr_t address, size;
      std::string name;
      stream >> std::hex >> address >> size >> name;
      if (name == "__thread_data") {
        tls.data = address;
        tls.dataBytes = size;
        tls.end = std::max(tls.end, address + size);
      }
      if (name == "__thread_vars") {
        tls.descriptors = address;
        tls.descriptorBytes = size;
      }
      if (name == "__thread_bss") {
        if (!tls.data)
          tls.data = address;
        tls.end = std::max(tls.end, address + size);
      }
    }
  }
  if (tls.descriptorBytes) {
    if (!tls.data || tls.end <= tls.data) {
      close(module);
      return false;
    }
    tls_images.push_back(tls);
  }
  close(module);
  return true;
}

bool bind_imports(const std::vector<std::string> &binds, size_t &importCount,
                  unsigned &unresolvedCount) {
  std::map<std::string, void *> cache;
  unresolvedCount = 0;
  for (const auto &ln : binds) {
    std::istringstream s(ln);
    std::string tag, n;
    uintptr_t a;
    long add;
    s >> tag >> std::hex >> a >> std::dec >> add >> n;
    void *p;
    auto it = cache.find(n);
    if (it != cache.end()) {
      p = it->second;
    } else {
      p = resolve_darwin_symbol(n);
      if (!p && !absent_platform_class(n)) {
        ++unresolvedCount;
        p = trap(n);
      }
      cache[n] = p;
    }
    *(uintptr_t *)a = (uintptr_t)p + add;
  }
  importCount = cache.size();
  if (trap_arena && mprotect(trap_arena, 1048576, PROT_READ | PROT_EXEC))
    return false;
  return true;
}

void setup_unwind(const std::vector<std::string> &entries) {
  std::vector<unsigned char> cie;
  emit32(cie, 0);
  constexpr int returnRegister = 16;
  for (auto c : {1, 'z' + 0, 'P' + 0, 'L' + 0, 'R' + 0, 0, 1, 0x78,
                 returnRegister, 11, 0})
    cie.push_back(c);
  emit64(cie, (uintptr_t)dlsym(RTLD_DEFAULT, "__gxx_personality_v0"));
  cie.insert(cie.end(), {0, 0});
  cie.insert(cie.end(), {0x0c, 7, 8, 0x90, 1});
  record(cie);
  const unsigned regs[] = {0, 3, 12, 13, 14, 15, 6};
  for (const auto &line : entries) {
    std::istringstream s(line);
    std::string tag;
    uintptr_t addr, len, enc, lsda;
    s >> tag >> std::hex >> addr >> len >> enc >> lsda;
    std::vector<unsigned char> b;
    emit32(b, ehframe.size() + 4);
    emit64(b, addr);
    emit64(b, len);
    b.push_back(8);
    emit64(b, lsda);
    b.insert(b.end(), {0x0c, 6, 16, 0x86, 2});
    unsigned offset = (enc >> 16) & 255;
    for (unsigned i = 0; i < 5; i++) {
      unsigned reg = (enc >> (3 * i)) & 7;
      if (reg && reg <= 6) {
        b.push_back(0x80 | regs[reg]);
        uleb(b, offset + 2 - i);
      }
    }
    record(b);
  }
  emit32(ehframe, 0);
  auto fn = (void (*)(void *))dlsym(RTLD_DEFAULT, "__register_frame");
  if (!fn) {
    fputs("missing ELF unwind registration\n", stderr);
    _exit(86);
  }
  fn(ehframe.data());
  fprintf(stderr, "UNWIND registered %zu compact frame entries\n",
          entries.size());
}

bool run_core_constructors(
    const std::vector<std::pair<uintptr_t, std::string>> &ctors, bool verbose) {
  // Initialize the original C/C++ core region. AppKit/Swift UI constructors
  // remain outside this compatibility boundary.
  // The constructor table retains these object-file anchors across original
  // releases. Follow its order rather than guessing a version's text range.
  auto firstCore = std::find_if(ctors.begin(), ctors.end(), [](const auto &c) {
    return c.second == "__GLOBAL__sub_I_wetap_net.cpp";
  });
  const auto lastCore =
      std::find_if(ctors.begin(), ctors.end(), [](const auto &c) {
        return c.second == "__GLOBAL__sub_I_MMKV.cpp";
      });
  if (firstCore == ctors.end() || lastCore == ctors.end() ||
      firstCore >= lastCore) {
    fputs("unsupported constructor layout: core anchors are missing\n", stderr);
    return false;
  }
  while (firstCore != ctors.begin() &&
         std::prev(firstCore)->second.rfind("___cxx_global_var_init", 0) == 0)
    --firstCore;
  for (auto current = ctors.begin(); current != ctors.end(); ++current) {
    const auto &[addr, name] = *current;
    if (current < firstCore || current > lastCore)
      continue;
    if (verbose)
      fprintf(stderr, "CTOR %lx %s\n", addr, name.c_str());
    ((void (*)())addr)();
  }
  fprintf(stderr, "CORE_CONSTRUCTORS_RETURNED\n");
  return true;
}
