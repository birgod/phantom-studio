#include "os/PhFile.hpp"

#include "core/PhDateTime.hpp"
#include "core/PhString.hpp"
#include "os/PhEnvironment.hpp"
#include "os/PhFileMounts.hpp"
#include "os/PhFilePack.hpp"
#include "os/PhFilePath.hpp"

#include <algorithm>
#include <cstring>
#include <format>
#include <sstream>
#include <system_error>

#if defined(PH_PLATFORM_WINDOWS)
// clang-format off
#include <windows.h>
#include <shellapi.h>
// clang-format on
#include <chrono>
#include <thread>
#elif defined(PH_PLATFORM_LINUX) || defined(PH_PLATFORM_MACOS)
#include <chrono>
#include <ctime>
#include <fstream>
#endif

namespace {

bool hasFlag(PhFile::OpenMode value, PhFile::OpenMode flag) {
  return (static_cast<uint32_t>(value) & static_cast<uint32_t>(flag)) != 0;
}

std::string pathString(const std::filesystem::path &path) {
  return PhFilePath::toUtf8(path);
}

std::string normalizeLineEndings(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  for (size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (c == '\r') {
      if (i + 1 < text.size() && text[i + 1] == '\n')
        ++i;
      out.push_back('\n');
    } else {
      out.push_back(c);
    }
  }
  return out;
}

// Pick a unique destination name in dir for base, appending .N on collision.
std::filesystem::path uniqueIn(const std::filesystem::path &dir,
                               const std::string &base) {
  namespace fs = std::filesystem;
  std::error_code ec;
  fs::path dest = dir / base;
  for (int n = 1; fs::exists(dest, ec); ++n)
    dest = dir / (base + "." + std::to_string(n));
  return dest;
}

// The trash PhFilePath::setTrashRoot names in place of the OS's.
bool trashInto(const std::filesystem::path &root,
               const std::filesystem::path &src) {
  namespace fs = std::filesystem;
  std::error_code ec;
  fs::create_directories(root, ec);
  const fs::path abs = fs::absolute(src, ec);
  if (ec || abs.filename().empty())
    return false;
  const fs::path dest = uniqueIn(root, pathString(abs.filename()));
  fs::rename(abs, dest, ec);
  if (ec) { // cross-device: copy then remove
    ec.clear();
    fs::copy(abs, dest, fs::copy_options::recursive, ec);
    if (ec)
      return false;
    fs::remove_all(abs, ec);
  }
  return !ec;
}

#if defined(PH_PLATFORM_LINUX)
// Percent-encode a path for a .trashinfo Path field (keep '/' and unreserved).
std::string urlEncodePath(const std::string &p) {
  static const char *hex = "0123456789ABCDEF";
  std::string out;
  for (unsigned char c : p) {
    if (PhString::isAsciiAlnum(c) || c == '/' || c == '-' || c == '_' ||
        c == '.' || c == '~')
      out += static_cast<char>(c);
    else {
      out += '%';
      out += hex[c >> 4];
      out += hex[c & 0xF];
    }
  }
  return out;
}

// Move to trash following the freedesktop.org Trash specification.
bool trashLinux(const std::filesystem::path &src) {
  namespace fs = std::filesystem;
  std::error_code ec;
  const auto xdg = PhEnvironment::get("XDG_DATA_HOME");
  const auto home = PhEnvironment::get("HOME");
  fs::path dataHome = xdg    ? PhFilePath::fromUtf8(*xdg)
                      : home ? PhFilePath::fromUtf8(*home) / ".local" / "share"
                             : fs::path{};
  if (dataHome.empty())
    return false;

  const fs::path filesDir = dataHome / "Trash" / "files";
  const fs::path infoDir = dataHome / "Trash" / "info";
  fs::create_directories(filesDir, ec);
  fs::create_directories(infoDir, ec);
  if (ec)
    return false;

  const fs::path abs = fs::absolute(src, ec);
  const std::string base = pathString(abs.filename());
  if (base.empty())
    return false;

  const fs::path dest = uniqueIn(filesDir, base);
  const fs::path info = infoDir / (pathString(dest.filename()) + ".trashinfo");

  {
    std::ofstream os(info);
    if (!os)
      return false;
    const std::time_t t =
        std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    char when[32] = {};
    std::strftime(when, sizeof(when), "%Y-%m-%dT%H:%M:%S", std::localtime(&t));
    os << "[Trash Info]\nPath=" << urlEncodePath(pathString(abs))
       << "\nDeletionDate=" << when << "\n";
  }

  fs::rename(abs, dest, ec);
  if (ec) { // cross-device: copy then remove
    ec.clear();
    fs::copy(abs, dest, fs::copy_options::recursive, ec);
    if (ec) {
      fs::remove(info);
      return false;
    }
    fs::remove_all(abs, ec);
  }
  return true;
}
#endif

#if defined(PH_PLATFORM_MACOS)
bool trashMacOS(const std::filesystem::path &src) {
  namespace fs = std::filesystem;
  const auto home = PhEnvironment::get("HOME");
  if (!home)
    return false;
  const fs::path trashDir = PhFilePath::fromUtf8(*home) / ".Trash";
  std::error_code ec;
  fs::create_directories(trashDir, ec);
  const fs::path abs = fs::absolute(src, ec);
  const fs::path dest = uniqueIn(trashDir, pathString(abs.filename()));
  fs::rename(abs, dest, ec);
  if (ec) {
    ec.clear();
    fs::copy(abs, dest, fs::copy_options::recursive, ec);
    if (ec)
      return false;
    fs::remove_all(abs, ec);
  }
  return true;
}
#endif

#if defined(PH_PLATFORM_WINDOWS)
bool trashWindows(const std::filesystem::path &src) {
  std::wstring from = src.wstring();
  from.push_back(L'\0'); // SHFileOperation needs a double-null terminator
  SHFILEOPSTRUCTW op = {};
  op.wFunc = FO_DELETE;
  op.pFrom = from.c_str();
  op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
  return SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted;
}
#endif

// What a write adds to has to be there first: the file as it was shipped, for
// one of an exported project that is written for the first time.
bool bringOver(const std::string &path, const std::filesystem::path &target) {
  std::error_code ec;
  const auto source = PhFilePath::resolve(path);
  if (std::filesystem::exists(target, ec) || source == target)
    return true;
  if (const auto packed = PhFileMounts::packed(source)) {
    const auto bytes = packed->pack->read(packed->name);
    std::ofstream out(target, std::ios::binary);
    if (bytes)
      out.write(reinterpret_cast<const char *>(bytes->data()),
                static_cast<std::streamsize>(bytes->size()));
    return bytes && out;
  }
  if (std::filesystem::is_regular_file(source, ec))
    return std::filesystem::copy_file(source, target, ec);
  return true;
}

std::string errorMessage(const std::error_code &ec) {
  return ec ? ec.message() : std::string{};
}

} // namespace

PhFile::PhFile() = default;

PhFile::PhFile(std::string path) : _path(std::move(path)) {}

PhFile::~PhFile() { close(); }

PhFile::PhFile(PhFile &&other) noexcept
    : _path(std::move(other._path)), _stream(std::move(other._stream)),
      _packed(std::exchange(other._packed, std::nullopt)),
      _packedAt(other._packedAt), _mode(other._mode),
      _error(std::move(other._error)) {
  other._mode = NotOpen;
}

PhFile &PhFile::operator=(PhFile &&other) noexcept {
  if (this == &other)
    return *this;
  close();
  _path = std::move(other._path);
  _stream = std::move(other._stream);
  _packed = std::exchange(other._packed, std::nullopt);
  _packedAt = other._packedAt;
  _mode = other._mode;
  _error = std::move(other._error);
  other._mode = NotOpen;
  return *this;
}

void PhFile::setPath(std::string path) {
  if (isOpen())
    close();
  _path = std::move(path);
}

const std::string &PhFile::path() const { return _path; }

std::filesystem::path PhFile::resolvedPath() const {
  return PhFilePath::resolve(_path);
}

bool PhFile::open(OpenMode mode) {
  close();
  clearError();

  if (_path.empty()) {
    setError("File path is empty.");
    return false;
  }

  const bool writes = hasFlag(mode, WriteOnly);
  if (!writes && openPacked()) {
    _mode = mode;
    return true;
  }
  const auto resolved =
      writes ? PhFilePath::resolveForWriting(_path) : resolvedPath();
  if (writes) {
    std::error_code ec;
    const auto parent = resolved.parent_path();
    if (!parent.empty())
      std::filesystem::create_directories(parent, ec);
    if (ec) {
      setError(ec.message());
      return false;
    }
    const bool addsTo = hasFlag(mode, ReadOnly) || hasFlag(mode, Append);
    if (addsTo && !hasFlag(mode, Truncate) && !bringOver(_path, resolved)) {
      setError("Failed to copy file: " + pathString(resolved));
      return false;
    }
  }

  _stream.open(resolved, toStdMode(mode));
  if (!_stream.is_open()) {
    setError("Failed to open file: " + pathString(resolved));
    _mode = NotOpen;
    return false;
  }

  _mode = mode;
  return true;
}

bool PhFile::openPacked() {
  const auto packed = PhFileMounts::packed(resolvedPath());
  if (!packed)
    return false;
  _packed = packed->pack->read(packed->name);
  _packedAt = 0;
  return _packed.has_value();
}

size_t PhFile::readPacked(uint8_t *data, size_t size) {
  const size_t count = std::min(size, _packed->size() - _packedAt);
  if (count > 0)
    std::memcpy(data, _packed->data() + _packedAt, count);
  _packedAt += count;
  return count;
}

bool PhFile::open(const std::string &path, OpenMode mode) {
  setPath(path);
  return open(mode);
}

void PhFile::close() {
  if (_stream.is_open())
    _stream.close();
  _packed.reset();
  _mode = NotOpen;
}

bool PhFile::isOpen() const { return _packed || _stream.is_open(); }

PhFile::OpenMode PhFile::openMode() const { return _mode; }

std::string PhFile::readAll() {
  if (!isOpen() || !hasFlag(_mode, ReadOnly)) {
    setError("File is not open for reading.");
    return {};
  }

  if (hasFlag(_mode, Text) && _packed) {
    clearError();
    _packedAt = _packed->size();
    return normalizeLineEndings(
        {reinterpret_cast<const char *>(_packed->data()), _packed->size()});
  }
  if (hasFlag(_mode, Text)) {
    _stream.clear();
    _stream.seekg(0, std::ios::beg);
    std::ostringstream ss;
    ss << _stream.rdbuf();
    if (_stream.bad()) {
      setError("Failed to read file.");
      return {};
    }
    clearError();
    return normalizeLineEndings(ss.str());
  }

  const auto bytes = readAllBytes();
  return std::string(reinterpret_cast<const char *>(bytes.data()),
                     bytes.size());
}

std::vector<uint8_t> PhFile::readAllBytes() {
  if (!isOpen() || !hasFlag(_mode, ReadOnly)) {
    setError("File is not open for reading.");
    return {};
  }

  if (_packed) {
    clearError();
    _packedAt = _packed->size();
    return *_packed;
  }

  const auto oldPosition = _stream.tellg();
  _stream.seekg(0, std::ios::end);
  const auto end = _stream.tellg();
  _stream.seekg(0, std::ios::beg);

  if (end < 0) {
    setError("Failed to determine file size.");
    if (oldPosition >= 0)
      _stream.seekg(oldPosition);
    return {};
  }

  std::vector<uint8_t> result(static_cast<size_t>(end));
  if (!result.empty())
    _stream.read(reinterpret_cast<char *>(result.data()),
                 static_cast<std::streamsize>(result.size()));
  if (_stream.bad()) {
    setError("Failed to read file.");
    return {};
  }

  clearError();
  return result;
}

size_t PhFile::read(uint8_t *data, size_t size) {
  if (!data || size == 0)
    return 0;
  if (!isOpen() || !hasFlag(_mode, ReadOnly)) {
    setError("File is not open for reading.");
    return 0;
  }

  if (_packed) {
    clearError();
    return readPacked(data, size);
  }
  _stream.read(reinterpret_cast<char *>(data),
               static_cast<std::streamsize>(size));
  if (_stream.bad()) {
    setError("Failed to read file.");
    return 0;
  }
  clearError();
  return static_cast<size_t>(_stream.gcount());
}

bool PhFile::write(std::string_view data) {
  if (hasFlag(_mode, Text)) {
    const std::string normalized = normalizeLineEndings(data);
    return write(reinterpret_cast<const uint8_t *>(normalized.data()),
                 normalized.size());
  }
  return write(reinterpret_cast<const uint8_t *>(data.data()), data.size());
}

bool PhFile::write(const uint8_t *data, size_t size) {
  if (!isOpen() || !hasFlag(_mode, WriteOnly)) {
    setError("File is not open for writing.");
    return false;
  }
  if (!data && size > 0) {
    setError("Write buffer is null.");
    return false;
  }

  _stream.write(reinterpret_cast<const char *>(data),
                static_cast<std::streamsize>(size));
  if (!_stream.good()) {
    setError("Failed to write file.");
    return false;
  }
  clearError();
  return true;
}

bool PhFile::write(const std::vector<uint8_t> &data) {
  return write(data.data(), data.size());
}

bool PhFile::flush() {
  if (!isOpen()) {
    setError("File is not open.");
    return false;
  }
  _stream.flush();
  if (!_stream.good()) {
    setError("Failed to flush file.");
    return false;
  }
  clearError();
  return true;
}

bool PhFile::seek(uint64_t position) {
  if (!isOpen()) {
    setError("File is not open.");
    return false;
  }
  if (_packed) {
    if (position > _packed->size()) {
      setError("Failed to seek file.");
      return false;
    }
    _packedAt = static_cast<size_t>(position);
    clearError();
    return true;
  }
  _stream.clear();
  if (hasFlag(_mode, ReadOnly))
    _stream.seekg(static_cast<std::streamoff>(position));
  if (hasFlag(_mode, WriteOnly))
    _stream.seekp(static_cast<std::streamoff>(position));
  if (!_stream.good()) {
    setError("Failed to seek file.");
    return false;
  }
  clearError();
  return true;
}

uint64_t PhFile::position() {
  if (!isOpen())
    return 0;
  if (_packed)
    return _packedAt;
  const auto pos = hasFlag(_mode, ReadOnly) ? _stream.tellg() : _stream.tellp();
  return pos < 0 ? 0 : static_cast<uint64_t>(pos);
}

uint64_t PhFile::size() const {
  if (_path.empty())
    return 0;
  return size(_path);
}

bool PhFile::atEnd() {
  if (!isOpen() || !hasFlag(_mode, ReadOnly))
    return true;
  if (_packed)
    return _packedAt == _packed->size();
  return _stream.peek() == std::char_traits<char>::eof();
}

std::string PhFile::errorString() const { return _error; }

bool PhFile::exists(const std::string &path) {
  std::error_code ec;
  const auto resolved = PhFilePath::resolve(path);
  return PhFileMounts::packed(resolved) ||
         (std::filesystem::exists(resolved, ec) && !ec);
}

bool PhFile::isFile(const std::string &path) {
  std::error_code ec;
  const auto resolved = PhFilePath::resolve(path);
  if (const auto packed = PhFileMounts::packed(resolved);
      packed && packed->pack->has(packed->name))
    return true;
  return std::filesystem::is_regular_file(resolved, ec) && !ec;
}

bool PhFile::isDirectory(const std::string &path) {
  std::error_code ec;
  const auto resolved = PhFilePath::resolve(path);
  if (const auto packed = PhFileMounts::packed(resolved);
      packed && packed->pack->isFolder(packed->name))
    return true;
  return std::filesystem::is_directory(resolved, ec) && !ec;
}

uint64_t PhFile::size(const std::string &path) {
  std::error_code ec;
  const auto resolved = PhFilePath::resolve(path);
  if (const auto packed = PhFileMounts::packed(resolved))
    return packed->pack->size(packed->name);
  const auto result = std::filesystem::file_size(resolved, ec);
  return ec ? 0 : static_cast<uint64_t>(result);
}

bool PhFile::remove(const std::string &path) {
  std::error_code ec;
  // Of an exported project only what was written since: what it was shipped
  // with is then there again.
  return std::filesystem::remove(PhFilePath::resolveForWriting(path), ec) &&
         !ec;
}

bool PhFile::removeAll(const std::string &path) {
  std::error_code ec;
  std::filesystem::remove_all(PhFilePath::resolveForWriting(path), ec);
  return !ec;
}

bool PhFile::moveToTrash(const std::string &path) {
  const auto resolved = PhFilePath::resolve(path);
  std::error_code ec;
  if (!std::filesystem::exists(resolved, ec))
    return false;
  if (const auto root = PhFilePath::trashRoot(); !root.empty())
    return trashInto(root, resolved);
#if defined(PH_PLATFORM_WINDOWS)
  return trashWindows(resolved);
#elif defined(PH_PLATFORM_MACOS)
  return trashMacOS(resolved);
#elif defined(PH_PLATFORM_LINUX)
  return trashLinux(resolved);
#else
  return false;
#endif
}

bool PhFile::rename(const std::string &from, const std::string &to) {
  std::error_code ec;
  const auto resolvedTo = PhFilePath::resolveForWriting(to);
  const auto parent = resolvedTo.parent_path();
  if (!parent.empty())
    std::filesystem::create_directories(parent, ec);
  if (ec)
    return false;
  const auto resolvedFrom = PhFilePath::resolveForWriting(from);
  std::filesystem::rename(resolvedFrom, resolvedTo, ec);
#if defined(PH_PLATFORM_WINDOWS)
  // A scanner or an indexer briefly holding the file, or one in the folder,
  // refuses the move; it lets go within moments.
  for (int retry = 0; retry < 10 && (ec.value() == ERROR_SHARING_VIOLATION ||
                                     ec.value() == ERROR_ACCESS_DENIED);
       ++retry) {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    std::filesystem::rename(resolvedFrom, resolvedTo, ec);
  }
#endif
  return !ec;
}

bool PhFile::copy(const std::string &from, const std::string &to,
                  bool overwrite) {
  std::error_code ec;
  const auto resolvedTo = PhFilePath::resolveForWriting(to);
  const auto parent = resolvedTo.parent_path();
  if (!parent.empty())
    std::filesystem::create_directories(parent, ec);
  if (ec)
    return false;
  if (PhFileMounts::packed(PhFilePath::resolve(from))) {
    if (std::filesystem::exists(resolvedTo, ec) && !overwrite)
      return false;
    PhFile in(from), out(to);
    return in.open(ReadOnly) && out.open(WriteOnly | Truncate) &&
           out.write(in.readAllBytes());
  }

  const auto options = overwrite
                           ? std::filesystem::copy_options::overwrite_existing
                           : std::filesystem::copy_options::none;
  return std::filesystem::copy_file(PhFilePath::resolve(from), resolvedTo,
                                    options, ec) &&
         !ec;
}

bool PhFile::writeTextIfChanged(const std::string &path,
                                const std::string &text) {
  {
    PhFile existing(path);
    if (existing.open(ReadOnly | Text) && existing.readAll() == text)
      return true;
  }
  PhFile file(path);
  if (!file.open(WriteOnly | Truncate | Text))
    return false;
  return file.write(text);
}

std::string PhFile::nameOfTake(const std::string &path) {
  const size_t hole = path.find("{}");
  if (hole == std::string::npos)
    return path;
  const PhDateTime now = PhDateTime::now();
  const std::string time =
      std::format("{:04}{:02}{:02}-{:02}{:02}{:02}", now.year(), now.month(),
                  now.day(), now.hour(), now.minute(), now.second());
  for (int take = 1;; ++take) {
    std::string name = path;
    name.replace(hole, 2, take > 1 ? std::format("{}-{}", time, take) : time);
    if (!exists(name))
      return name;
  }
}

std::vector<std::string> PhFile::list(const std::string &folder) {
  const auto resolved = PhFilePath::resolve(folder);
  std::vector<std::string> files;
  if (const auto mounted = PhFileMounts::list(resolved)) {
    for (const auto &file : *mounted)
      files.push_back(pathString(file));
    return files;
  }
  std::error_code ec;
  for (auto it = std::filesystem::recursive_directory_iterator(
           resolved, std::filesystem::directory_options::skip_permission_denied,
           ec);
       !ec && it != std::filesystem::recursive_directory_iterator();
       it.increment(ec))
    if (std::error_code none; it->is_regular_file(none))
      files.push_back(pathString(it->path()));
  return files;
}

bool PhFile::makeDir(const std::string &path) {
  std::error_code ec;
  return std::filesystem::create_directory(PhFilePath::resolveForWriting(path),
                                           ec) &&
         !ec;
}

bool PhFile::makePath(const std::string &path) {
  std::error_code ec;
  return std::filesystem::create_directories(
             PhFilePath::resolveForWriting(path), ec) &&
         !ec;
}

std::string PhFile::resolvePath(const std::string &path) {
  return PhFilePath::resolveString(path);
}

std::ios::openmode PhFile::toStdMode(OpenMode mode) const {
  std::ios::openmode stdMode = std::ios::binary;
  if (hasFlag(mode, Text))
    stdMode &= ~std::ios::binary;
  if (hasFlag(mode, ReadOnly))
    stdMode |= std::ios::in;
  if (hasFlag(mode, WriteOnly))
    stdMode |= std::ios::out;
  if (hasFlag(mode, Append))
    stdMode |= std::ios::app;
  if (hasFlag(mode, Truncate))
    stdMode |= std::ios::trunc;
  return stdMode;
}

void PhFile::setError(std::string error) { _error = std::move(error); }

void PhFile::clearError() { _error.clear(); }
