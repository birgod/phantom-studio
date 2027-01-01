#include "common/PhNamedFiles.hpp"

#include <core/PhString.hpp>
#include <os/PhFile.hpp>
#include <os/PhFilePath.hpp>
#include <serialization/PhArchiveFile.hpp>

#include <algorithm>
#include <filesystem>
#include <string_view>
#include <system_error>
#include <tuple>
#include <utility>

namespace fs = std::filesystem;

namespace {

constexpr const char *kName = "name";

// What a file may be called on every system.
std::string fileName(const std::string &name) {
  std::string out;
  for (const char c : PhString::trim(name))
    out += std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos ||
                   static_cast<unsigned char>(c) < 32
               ? '_'
               : c;
  while (!out.empty() && (out.back() == '.' || out.back() == ' '))
    out.pop_back();
  return out;
}

fs::path in(const std::string &folder) {
  return PhFilePath::userRoot() / PhFilePath::fromUtf8(folder);
}

// Whether it is a file there, and nothing elsewhere that somebody names.
bool isThere(const fs::path &file, const std::string &folder,
             const std::string &extension) {
  std::error_code none;
  return file.extension() == extension &&
         file.parent_path().lexically_normal() ==
             in(folder).lexically_normal() &&
         fs::is_regular_file(file, none);
}

} // namespace

PhNamedFiles::PhNamedFiles(std::string folder, std::string extension,
                           std::string what)
    : _folder(std::move(folder)), _extension(std::move(extension)),
      _what(std::move(what)) {}

std::vector<PhNamedFiles::File>
PhNamedFiles::all(const std::function<bool(const PhArchive &)> &isOne) const {
  std::vector<File> found;
  std::error_code none;
  for (fs::directory_iterator it(in(_folder), none), end; !none && it != end;
       it.increment(none)) {
    const std::string id = PhFilePath::toUtf8(it->path());
    if (const auto document = read(id); document && isOne(*document))
      found.push_back(
          {id, document->value(kName, PhFilePath::toUtf8(it->path().stem()))});
  }
  std::ranges::sort(found, [](const File &a, const File &b) {
    const std::string one = PhString::toLower(a.name),
                      other = PhString::toLower(b.name);
    return std::tie(one, a.id) < std::tie(other, b.id);
  });
  return found;
}

bool PhNamedFiles::has(const std::string &name) const {
  const std::string file = fileName(name);
  return !file.empty() &&
         isThere(in(_folder) / PhFilePath::fromUtf8(file + _extension), _folder,
                 _extension);
}

std::optional<PhArchive> PhNamedFiles::read(const std::string &id) const {
  if (!isThere(PhFilePath::fromUtf8(id), _folder, _extension))
    return std::nullopt;
  auto document = PhArchiveFile::read(id, PhArchive::Format::TOML);
  return document && document->isObject() ? std::move(document) : std::nullopt;
}

std::string PhNamedFiles::write(PhArchive document, const std::string &name,
                                std::string &error) const {
  if (fileName(name).empty()) {
    error = "A " + _what + " needs a name";
    return {};
  }
  const fs::path file =
      in(_folder) / PhFilePath::fromUtf8(fileName(name) + _extension);
  const std::string id = PhFilePath::toUtf8(file);
  std::error_code failed;
  fs::create_directories(in(_folder), failed);
  if (fs::exists(file, failed) && !PhFile::moveToTrash(id)) {
    error = "The " + _what + " " + name +
            " there is could not be moved to the trash";
    return {};
  }
  document[kName] = PhString::trim(name);
  if (!PhArchiveFile::write(id, std::move(document), PhArchive::Format::TOML)) {
    error = id + " could not be written";
    return {};
  }
  return id;
}

bool PhNamedFiles::remove(const std::string &id) const {
  return isThere(PhFilePath::fromUtf8(id), _folder, _extension) &&
         PhFile::moveToTrash(id);
}