#include "os/PhZipFile.hpp"

#include "os/PhFilePath.hpp"

#include <filesystem>
#include <fstream>
#include <utility>

#include <miniz.h>

namespace {

// Through a stream: miniz's own cannot open a path outside the ANSI code page
// on Windows.
class Reader {
public:
  explicit Reader(const std::string &archive)
      : _file(PhFilePath::resolve(archive), std::ios::binary) {
    if (!_file.seekg(0, std::ios::end))
      return;
    _zip.m_pRead = readAt;
    _zip.m_pIO_opaque = &_file;
    _isOpen =
        mz_zip_reader_init(&_zip, static_cast<mz_uint64>(_file.tellg()), 0);
  }
  ~Reader() {
    if (_isOpen)
      mz_zip_reader_end(&_zip);
  }
  Reader(const Reader &) = delete;
  Reader &operator=(const Reader &) = delete;

  explicit operator bool() const { return _isOpen; }
  mz_zip_archive *get() { return &_zip; }

private:
  static size_t readAt(void *opaque, mz_uint64 offset, void *buffer,
                       size_t size) {
    auto &in = *static_cast<std::ifstream *>(opaque);
    in.clear();
    in.seekg(static_cast<std::streamoff>(offset));
    in.read(static_cast<char *>(buffer), static_cast<std::streamsize>(size));
    return static_cast<size_t>(in.gcount());
  }

  std::ifstream _file;
  mz_zip_archive _zip{};
  bool _isOpen = false;
};

} // namespace

std::optional<std::string> phReadFromZip(const std::string &archive,
                                         const std::string &name, size_t most) {
  Reader zip(archive);
  mz_uint32 index = 0;
  mz_zip_archive_file_stat stat;
  if (!zip ||
      !mz_zip_reader_locate_file_v2(zip.get(), name.c_str(), nullptr, 0,
                                    &index) ||
      !mz_zip_reader_file_stat(zip.get(), index, &stat) ||
      stat.m_uncomp_size > most)
    return std::nullopt;
  std::string bytes(static_cast<size_t>(stat.m_uncomp_size), '\0');
  if (!mz_zip_reader_extract_to_mem(zip.get(), index, bytes.data(),
                                    bytes.size(), 0))
    return std::nullopt;
  return bytes;
}

std::optional<std::vector<PhZipEntry>> phListZip(const std::string &archive) {
  Reader zip(archive);
  if (!zip)
    return std::nullopt;
  std::vector<PhZipEntry> entries;
  const mz_uint count = mz_zip_reader_get_num_files(zip.get());
  for (mz_uint i = 0; i < count; ++i) {
    mz_zip_archive_file_stat stat;
    if (!mz_zip_reader_file_stat(zip.get(), i, &stat))
      return std::nullopt;
    if (!stat.m_is_directory)
      entries.push_back({stat.m_filename, stat.m_uncomp_size});
  }
  return entries;
}

bool phExtractFromZip(const std::string &archive, const std::string &name,
                      const std::string &target) {
  Reader zip(archive);
  mz_uint32 index = 0;
  if (!zip || !mz_zip_reader_locate_file_v2(zip.get(), name.c_str(), nullptr,
                                            MZ_ZIP_FLAG_CASE_SENSITIVE, &index))
    return false;
  const std::filesystem::path path = PhFilePath::resolve(target);
  std::error_code failed;
  std::filesystem::create_directories(path.parent_path(), failed);
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out)
    return false;
  const bool isWhole = mz_zip_reader_extract_to_callback(
      zip.get(), index,
      [](void *opaque, mz_uint64, const void *data, size_t size) {
        auto &to = *static_cast<std::ofstream *>(opaque);
        to.write(static_cast<const char *>(data),
                 static_cast<std::streamsize>(size));
        return to ? size : size_t{0};
      },
      &out, 0);
  out.close();
  if (isWhole && out)
    return true;
  std::filesystem::remove(path, failed);
  return false;
}

std::optional<std::map<std::string, std::string, std::less<>>>
phUnzip(std::string_view archive,
        const std::function<bool(std::string_view name)> &wanted, size_t most) {
  mz_zip_archive zip{};
  if (!mz_zip_reader_init_mem(&zip, archive.data(), archive.size(), 0))
    return std::nullopt;
  std::optional<std::map<std::string, std::string, std::less<>>> files;
  files.emplace();
  const mz_uint count = mz_zip_reader_get_num_files(&zip);
  for (mz_uint i = 0; i < count; ++i) {
    mz_zip_archive_file_stat stat;
    if (!mz_zip_reader_file_stat(&zip, i, &stat) || stat.m_is_directory ||
        !wanted(stat.m_filename))
      continue;
    if (stat.m_uncomp_size > most) {
      files.reset();
      break;
    }
    most -= static_cast<size_t>(stat.m_uncomp_size);
    std::string bytes(static_cast<size_t>(stat.m_uncomp_size), '\0');
    if (mz_zip_reader_extract_to_mem(&zip, i, bytes.data(), bytes.size(), 0))
      files->insert_or_assign(stat.m_filename, std::move(bytes));
  }
  mz_zip_reader_end(&zip);
  return files;
}
