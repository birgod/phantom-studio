#pragma once

#include "reflection/PhApi.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// One file out of a zip archive, for formats that are one with a name of their
// own (a GDTF fixture). `archive` is a path as PhFilePath::resolve takes it.
// Nothing when it is no archive, has no such file (whatever its case), or when
// it would be larger than `most` unpacked: what an archive claims of itself is
// not to fill the memory.
PH_API std::optional<std::string>
phReadFromZip(const std::string &archive, const std::string &name, size_t most);

struct PH_API PhZipEntry {
  std::string name;  // with '/'; as the archive has it, so it may lead anywhere
  uint64_t size = 0; // unpacked, as the archive says
};
// The files in a zip archive, its folders left out. Nothing when it is none.
PH_API std::optional<std::vector<PhZipEntry>>
phListZip(const std::string &archive);
// Unpacks one of them, by its very name, to `target`, whose folders are made.
// False, and nothing there, when it is broken or cannot be written.
PH_API bool phExtractFromZip(const std::string &archive,
                             const std::string &name,
                             const std::string &target);

// The files in an archive that was read already, by the names it has for them:
// those `wanted` says yes to. One that is broken is left out. Nothing when it
// is no archive, or when they would be larger than `most` together.
PH_API std::optional<std::map<std::string, std::string, std::less<>>>
phUnzip(std::string_view archive,
        const std::function<bool(std::string_view name)> &wanted, size_t most);
