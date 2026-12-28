#include "serialization/PhArchiveFile.hpp"

#include "core/PhLog.hpp"
#include "os/PhAtomicFile.hpp"
#include "os/PhFile.hpp"

#include <algorithm>
#include <list>
#include <mutex>
#include <utility>

namespace {

struct Ahead {
  std::string path;
  PhArchive::Format format{};
  std::string text;
  PhArchive document;
};

// Scenes wait here for no longer than it takes to open them; one that is never
// opened goes once this many others have come.
constexpr size_t kMostAhead = 8;

std::mutex &aheadMutex() {
  static std::mutex mutex;
  return mutex;
}
std::list<Ahead> &parsedAhead() {
  static std::list<Ahead> all;
  return all;
}

std::optional<Ahead> takeAhead(const std::string &path) {
  const std::lock_guard lock(aheadMutex());
  auto &all = parsedAhead();
  const auto found = std::ranges::find(all, path, &Ahead::path);
  if (found == all.end())
    return std::nullopt;
  Ahead taken = std::move(*found);
  all.erase(found);
  return taken;
}

} // namespace

namespace PhArchiveFile {

void parseAhead(const std::string &path, PhArchive::Format format,
                std::string text) {
  bool ok = false;
  PhArchive document = PhArchive::parse(text, format, &ok);
  if (!ok)
    return; // read() says why
  (void)takeAhead(path);
  const std::lock_guard lock(aheadMutex());
  auto &all = parsedAhead();
  all.push_back({path, format, std::move(text), std::move(document)});
  if (all.size() > kMostAhead)
    all.pop_front();
}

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
  const std::string text = file.readAll();
  PhArchive document;
  if (auto ahead = takeAhead(path);
      ahead && ahead->format == format && ahead->text == text) {
    document = std::move(ahead->document);
  } else {
    bool ok = false;
    document = PhArchive::parse(text, format, &ok);
    if (!ok)
      return std::nullopt;
  }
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
