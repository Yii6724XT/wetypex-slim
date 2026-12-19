#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

struct LoadedModuleData {
  std::vector<std::string> binds;
  std::vector<std::string> unwinds;
  std::vector<std::pair<uintptr_t, std::string>> ctors;
};

extern "C" void missing_symbol(const char *name);

bool load_macho_module(const std::string &moduleDir, LoadedModuleData &out);
bool bind_imports(const std::vector<std::string> &binds, size_t &importCount,
                  unsigned &unresolvedCount);
void setup_unwind(const std::vector<std::string> &entries);
bool run_core_constructors(
    const std::vector<std::pair<uintptr_t, std::string>> &ctors, bool verbose);
