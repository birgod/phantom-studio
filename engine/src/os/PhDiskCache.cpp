#include "os/PhDiskCache.hpp"

#include "core/PhFingerprint.hpp"
#include "os/PhAtomicFile.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <format>
#include <system_error>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace {

uint64_t fingerprintOf(const char *bytes, size_t size) {
  PhFingerprint print;
  print.add(bytes, size);
  return print.value();
}

} // namespace

PhDiskCache::PhDiskCache(std::string folder, uintmax_t mostBytes)
    : _folder(std::move(folder)), _mostBytes(mostBytes) {}

std::string PhDiskCache::pathOf(const std::string &key) const {
  return std::format("{}/{}", _folder, key);
}

std::optional<std::string> PhDiskCache::read(const std::string &key) const {
  const std::string path = pathOf(key);
  if (!PhFile::isFile(path))
    return std::nullopt;
  std::string bytes;
  {
    PhFile file(path);
    if (!file.open(PhFile::ReadOnly))
      return std::nullopt;
    bytes = file.readAll();
  }
  // Its own fingerprint is at the end of it.
  uint64_t print = 0;
  if (bytes.size() < sizeof(print))
    return std::nullopt;
  const size_t size = bytes.size() - sizeof(print);
  std::memcpy(&print, bytes.data() + size, sizeof(print));
  if (print != fingerprintOf(bytes.data(), size))
    return std::nullopt;
  bytes.resize(size);
  // It is of use: not the next to go.
  std::error_code ec;
  fs::last_write_time(PhFilePath::resolve(path),
                      fs::file_time_type::clock::now(), ec);
  return bytes;
}

void PhDiskCache::keep(const std::string &key, std::string bytes) const {
  const uint64_t print = fingerprintOf(bytes.data(), bytes.size());
  bytes.append(reinterpret_cast<const char *>(&print), sizeof(print));
  phWriteFileAtomically(pathOf(key), bytes);

  if (_kept.fetch_add(1) % 64 == 0)
    sweep();
}

void PhDiskCache::sweep() const {
  struct File {
    fs::path path;
    fs::file_time_type time;
    uintmax_t size;
  };
  std::vector<File> files;
  uintmax_t sum = 0;
  std::error_code ec;
  for (fs::directory_iterator at(PhFilePath::resolve(_folder), ec), end;
       !ec && at != end; at.increment(ec)) {
    std::error_code gone;
    const File file{at->path(), at->last_write_time(gone), at->file_size(gone)};
    if (gone)
      continue;
    sum += file.size;
    files.push_back(file);
  }
  if (sum <= _mostBytes)
    return;
  std::ranges::sort(files, {}, &File::time);
  for (const File &file : files) {
    if (sum <= _mostBytes / 4 * 3)
      break;
    std::error_code kept;
    if (fs::remove(file.path, kept))
      sum -= file.size;
  }
}
