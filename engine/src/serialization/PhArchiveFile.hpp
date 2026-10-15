#pragma once

#include "PhApi.hpp"
#include "PhArchive.hpp"
#include <cstdint>
#include <optional>
#include <string>

// The files a project is made of (phantom.toml, .asset, .res, .scene,
// prefabs), read and written in one place so each carries the version of the
// format it was written in. Bumped when a change would make an older reader
// misread a newer file. A file without one predates 0.1 and reads as 0.
//
//   2  2D siblings are stored back to front (a later one draws over an earlier
//      one); before, the first was in front. PhScene2dArchive reverses older
//      2D scenes and prefabs as it reads them.
namespace PhArchiveFile {

inline constexpr int64_t FormatVersion = 2;
inline constexpr const char *VersionKey = "formatVersion";

// Stamps the version at the top (TOML sorts keys, so after `__type` there).
PH_API bool write(const std::string &path, PhArchive document,
                  PhArchive::Format format);
// Empty when there is no file or it does not parse. A file from a newer engine
// is read anyway, with a warning: saving it here may drop what this version
// does not know.
PH_API std::optional<PhArchive> read(const std::string &path,
                                     PhArchive::Format format);

// The version `document` was written in (0 when it says none).
PH_API int64_t versionOf(const PhArchive &document);

} // namespace PhArchiveFile
