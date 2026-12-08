// What the engine's shared library exports is its own API, never a library
// linked into it: ELF symbol lookup is global, so an exported copy of yaml-cpp,
// mbedtls or SDL wins for every module loaded afterwards -- a plugin's own
// version, the system's that GStreamer or Qt loads -- and two versions over one
// allocation crash. Reads the library's dynamic symbol table.

#include "PhEngine.hpp"

#include <fstream>
#include <iterator>
#include <regex>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#ifdef __linux__
#include <dlfcn.h>
#include <elf.h>
#endif

namespace {

// Ours: C symbols named Ph / ph (or reserved for the toolchain), and C++
// symbols in a Ph namespace or class. A C++ function outside any namespace is
// the engine's own (its libraries keep to theirs); the standard library's
// instantiations are weak and every module carries its own.
bool isOurs(const std::string &name) {
  if (!name.starts_with("_Z"))
    return name.starts_with("Ph") || name.starts_with("ph") ||
           name.starts_with("PH") || name.starts_with("_");
  static const std::regex nested(
      R"(^_Z(?:T[VISTCHW]|GV|T[hv][n0-9_]*)?N[rVKRO]*([0-9]+))");
  std::smatch match;
  if (!std::regex_search(name, match, nested))
    return true;
  const std::string first = name.substr(match.position(0) + match.length(0),
                                        std::stoul(match[1].str()));
  return first.starts_with("Ph") || first.starts_with("ph") ||
         first == "__gnu_cxx";
}

#ifdef __linux__
// The defined, exported symbols of the ELF file at `path`.
std::vector<std::string> exportedSymbols(const std::string &path) {
  std::ifstream in(path, std::ios::binary);
  const std::vector<char> file((std::istreambuf_iterator<char>(in)),
                               std::istreambuf_iterator<char>());
  std::vector<std::string> names;
  if (file.size() < sizeof(Elf64_Ehdr))
    return names;
  const auto *header = reinterpret_cast<const Elf64_Ehdr *>(file.data());
  const auto *sections =
      reinterpret_cast<const Elf64_Shdr *>(file.data() + header->e_shoff);
  for (int i = 0; i < header->e_shnum; ++i) {
    if (sections[i].sh_type != SHT_DYNSYM)
      continue;
    const char *strings = file.data() + sections[sections[i].sh_link].sh_offset;
    const auto *symbols = reinterpret_cast<const Elf64_Sym *>(
        file.data() + sections[i].sh_offset);
    const size_t count = sections[i].sh_size / sizeof(Elf64_Sym);
    for (size_t s = 1; s < count; ++s) {
      const Elf64_Sym &symbol = symbols[s];
      const int bind = ELF64_ST_BIND(symbol.st_info);
      if (symbol.st_shndx == SHN_UNDEF ||
          (bind != STB_GLOBAL && bind != STB_WEAK && bind != STB_GNU_UNIQUE))
        continue;
      names.emplace_back(strings + symbol.st_name);
    }
  }
  return names;
}
#endif

} // namespace

TEST(PhEngineExports, TellsOursFromALibrarys) {
  EXPECT_TRUE(isOurs("PhEngineVersion"));
  EXPECT_TRUE(isOurs("_ZN8PhEngine11getInstanceEv"));
  EXPECT_TRUE(isOurs("_ZTV10PhResource"));
  EXPECT_TRUE(isOurs("_ZTVN6PhMeta4InfoE"));
  EXPECT_TRUE(isOurs("_ZNKSt6vectorIiSaIiEE4sizeEv"));
  EXPECT_TRUE(isOurs("_Z19describeSceneObjectRK8PhObject"));
  EXPECT_TRUE(isOurs("_edata"));
  EXPECT_FALSE(isOurs("SDL_Init"));
  EXPECT_FALSE(isOurs("FcInit"));
  EXPECT_FALSE(isOurs("_ZN4YAML4NodeC1Ev"));
  EXPECT_FALSE(isOurs("_ZNK4pugi8xml_node4nameEv"));
  EXPECT_FALSE(isOurs("_ZTIN6spdlog6loggerE"));
}

TEST(PhEngineExports, OnlyItsOwnSymbols) {
#ifndef __linux__
  GTEST_SKIP() << "a Windows DLL exports only what it marks";
#else
  Dl_info info{};
  ASSERT_NE(dladdr(reinterpret_cast<void *>(&PhEngine::getInstance), &info), 0);
  const std::vector<std::string> symbols = exportedSymbols(info.dli_fname);
  ASSERT_GT(symbols.size(), 1000u) << info.dli_fname;
  std::string foreign;
  int count = 0;
  for (const std::string &name : symbols)
    if (!isOurs(name) && ++count <= 20)
      foreign += "\n  " + name;
  EXPECT_EQ(count, 0) << info.dli_fname
                      << " exports others' symbols:" << foreign;
#endif
}
