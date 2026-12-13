#include "plugin/PhPluginArchive.hpp"

#include "os/PhFilePath.hpp"

#include <format>
#include <fstream>
#include <ranges>
#include <string_view>
#include <vector>

#include <miniz.h>

namespace fs = std::filesystem;

namespace {

// Read through a stream rather than miniz's fopen, which cannot open a path
// outside the ANSI code page on Windows, and rather than into memory: Torch's
// archive is 400 MB.
size_t readAt(void *opaque, mz_uint64 offset, void *buffer, size_t size) {
  auto &in = *static_cast<std::ifstream *>(opaque);
  in.clear();
  in.seekg(static_cast<std::streamoff>(offset));
  in.read(static_cast<char *>(buffer), static_cast<std::streamsize>(size));
  return static_cast<size_t>(in.gcount());
}

size_t writeTo(void *opaque, mz_uint64, const void *buffer, size_t size) {
  auto &out = *static_cast<std::ofstream *>(opaque);
  out.write(static_cast<const char *>(buffer),
            static_cast<std::streamsize>(size));
  return out ? size : 0;
}

// The parts of an entry's name, or nothing when it could land outside the
// folder it is unpacked into: absolute, a drive, a backslash, "." or "..".
std::vector<std::string> safeParts(std::string_view name) {
  std::vector<std::string> parts;
  if (name.empty() || name.front() == '/' ||
      name.find_first_of("\\:") != std::string_view::npos)
    return {};
  for (auto part : name | std::views::split('/')) {
    std::string_view piece(part.begin(), part.end());
    if (piece.empty())
      continue;
    if (piece == "." || piece == "..")
      return {};
    parts.emplace_back(piece);
  }
  return parts;
}

class Archive {
public:
  explicit Archive(const fs::path &path) : _in(path, std::ios::binary) {}
  ~Archive() {
    if (_open)
      mz_zip_reader_end(&_zip);
  }
  Archive(const Archive &) = delete;
  Archive &operator=(const Archive &) = delete;

  bool open() {
    if (!_in)
      return false;
    _in.seekg(0, std::ios::end);
    const auto size = static_cast<mz_uint64>(_in.tellg());
    _zip.m_pRead = readAt;
    _zip.m_pIO_opaque = &_in;
    _open = mz_zip_reader_init(&_zip, size, 0);
    return _open;
  }
  mz_zip_archive &zip() { return _zip; }
  const char *lastError() {
    return mz_zip_get_error_string(mz_zip_get_last_error(&_zip));
  }

private:
  std::ifstream _in;
  mz_zip_archive _zip{};
  bool _open = false;
};

constexpr unsigned kTypeMask = 0170000;
constexpr unsigned kLink = 0120000;
constexpr unsigned kExecutable = 0111;

} // namespace

std::string phUnpackPluginArchive(const fs::path &archivePath,
                                  const fs::path &into, std::string &error) {
  Archive archive(archivePath);
  if (!archive.open()) {
    error = std::format("cannot read it as a zip: {}", archive.lastError());
    return {};
  }
  mz_zip_archive &zip = archive.zip();
  const mz_uint count = mz_zip_reader_get_num_files(&zip);

  // Checked whole before a byte is written.
  std::string id;
  for (mz_uint i = 0; i < count; ++i) {
    mz_zip_archive_file_stat stat;
    if (!mz_zip_reader_file_stat(&zip, i, &stat)) {
      error = std::format("cannot read entry {}: {}", i, archive.lastError());
      return {};
    }
    const std::vector<std::string> parts = safeParts(stat.m_filename);
    if (parts.empty()) {
      error = std::format("'{}' would land outside the plugin's folder",
                          stat.m_filename);
      return {};
    }
    if (id.empty())
      id = parts.front();
    if (parts.front() != id) {
      error = std::format("it holds more than one folder ('{}' and '{}')", id,
                          parts.front());
      return {};
    }
    if (((stat.m_external_attr >> 16) & kTypeMask) == kLink) {
      error = std::format("'{}' is a link", stat.m_filename);
      return {};
    }
  }
  if (id.empty()) {
    error = "it is empty";
    return {};
  }

  std::error_code fsError;
  fs::remove_all(into / id, fsError);
  for (mz_uint i = 0; i < count; ++i) {
    mz_zip_archive_file_stat stat;
    mz_zip_reader_file_stat(&zip, i, &stat);
    fs::path target = into;
    for (const auto &part : safeParts(stat.m_filename))
      target /= PhFilePath::fromUtf8(part);
    if (mz_zip_reader_is_file_a_directory(&zip, i)) {
      fs::create_directories(target, fsError);
      continue;
    }
    fs::create_directories(target.parent_path(), fsError);
    std::ofstream out(target, std::ios::binary | std::ios::trunc);
    if (!out || !mz_zip_reader_extract_to_callback(&zip, i, writeTo, &out, 0) ||
        !out.flush()) {
      error = std::format("cannot unpack '{}': {}", stat.m_filename,
                          archive.lastError());
      return {};
    }
    out.close();
    // What the zip recorded as executable stays so (a helper program a
    // plugin starts); the rest keeps what a new file gets.
    if ((stat.m_external_attr >> 16) & kExecutable)
      fs::permissions(target,
                      fs::perms::owner_exec | fs::perms::group_exec |
                          fs::perms::others_exec,
                      fs::perm_options::add, fsError);
  }
  return id;
}
