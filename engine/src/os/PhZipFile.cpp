#include "os/PhZipFile.hpp"

#include "os/PhFilePath.hpp"

#include <fstream>
#include <utility>

#include <miniz.h>

namespace {

// Through a stream: miniz's own cannot open a path outside the ANSI code page
// on Windows.
size_t readAt(void *opaque, mz_uint64 offset, void *buffer, size_t size) {
  auto &in = *static_cast<std::ifstream *>(opaque);
  in.clear();
  in.seekg(static_cast<std::streamoff>(offset));
  in.read(static_cast<char *>(buffer), static_cast<std::streamsize>(size));
  return static_cast<size_t>(in.gcount());
}

} // namespace

std::optional<std::string> phReadFromZip(const std::string &archive,
                                         const std::string &name, size_t most) {
  std::ifstream file(PhFilePath::resolve(archive), std::ios::binary);
  if (!file.seekg(0, std::ios::end))
    return std::nullopt;
  mz_zip_archive zip{};
  zip.m_pRead = readAt;
  zip.m_pIO_opaque = &file;
  if (!mz_zip_reader_init(&zip, static_cast<mz_uint64>(file.tellg()), 0))
    return std::nullopt;
  std::optional<std::string> found;
  mz_uint32 index = 0;
  mz_zip_archive_file_stat stat;
  if (mz_zip_reader_locate_file_v2(&zip, name.c_str(), nullptr, 0, &index) &&
      mz_zip_reader_file_stat(&zip, index, &stat) &&
      stat.m_uncomp_size <= most) {
    std::string bytes(static_cast<size_t>(stat.m_uncomp_size), '\0');
    if (mz_zip_reader_extract_to_mem(&zip, index, bytes.data(), bytes.size(),
                                     0))
      found = std::move(bytes);
  }
  mz_zip_reader_end(&zip);
  return found;
}