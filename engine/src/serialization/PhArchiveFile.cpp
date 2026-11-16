#include "serialization/PhArchiveFile.hpp"

#include "core/PhLog.hpp"
#include "os/PhAtomicFile.hpp"
#include "os/PhFile.hpp"

namespace PhArchiveFile {

bool write(const std::string &path, PhArchive document,
           PhArchive::Format format) {
  if (document.isObject()) {
    document.remove(VersionKey);
    auto &members = document.members();
    members.insert(members.begin(), {VersionKey, PhArchive(FormatVersion)});
  }
  // Whole or not at all: a scene half-written when the power went is lost.
  return phWriteFileAtomically(path, document.dump(format), /*text=*/true);
}

std::optional<PhArchive> read(const std::string &path,
                              PhArchive::Format format) {
  PhFile file(path);
  if (!file.open(PhFile::ReadOnly | PhFile::Text))
    return std::nullopt;
  bool ok = false;
  PhArchive document = PhArchive::parse(file.readAll(), format, &ok);
  if (!ok)
    return std::nullopt;
  if (const PhArchive *version = document.find(VersionKey);
      version && version->asInt() > FormatVersion)
    PH_LOG_WARN("'{}' was written by a newer Phantom Studio (format {}, this "
                "one reads {}); saving it here may lose what this version "
                "does not know",
                path, version->asInt(), FormatVersion);
  return document;
}

int64_t versionOf(const PhArchive &document) {
  const PhArchive *version = document.find(VersionKey);
  return version ? version->asInt() : 0;
}

} // namespace PhArchiveFile
