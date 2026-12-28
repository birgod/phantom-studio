#pragma once

#include "reflection/PhApi.hpp"
#include "serialization/PhArchive.hpp"

#include <cstdint>
#include <optional>
#include <string>

// The files a project is made of (phantom.toml, .asset, .res, .scene,
// prefabs), read and written in one place so each carries the version of the
// format it was written in. Bumped when a change would make an older reader
// misread a newer file. A file without one predates 0.1 and reads as 0.
//
//   2  Layer siblings are stored back to front (a later one draws over an
//      earlier one). Older files are not read back.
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

// On a loading thread: parses the text of a file, for the next read() of it to
// have at once. That one reads the file all the same, and parses it where it
// has another text by then. Only the last few are kept.
PH_API void parseAhead(const std::string &path, PhArchive::Format format,
                       std::string text);

// The version `document` was written in (0 when it says none).
PH_API int64_t versionOf(const PhArchive &document);

} // namespace PhArchiveFile
