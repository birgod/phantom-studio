#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

class PH_API PhFile {
public:
  enum OpenMode : uint32_t {
    NotOpen = 0,
    ReadOnly = 1 << 0,
    WriteOnly = 1 << 1,
    ReadWrite = ReadOnly | WriteOnly,
    Append = 1 << 2,
    Truncate = 1 << 3,
    Text = 1 << 4,
  };

  PhFile();
  explicit PhFile(std::string path);
  ~PhFile();

  PhFile(const PhFile &) = delete;
  PhFile &operator=(const PhFile &) = delete;
  PhFile(PhFile &&) noexcept;
  PhFile &operator=(PhFile &&) noexcept;

  void setPath(std::string path);
  const std::string &path() const;
  std::filesystem::path resolvedPath() const;

  bool open(OpenMode mode);
  bool open(const std::string &path, OpenMode mode);
  void close();
  bool isOpen() const;
  OpenMode openMode() const;

  std::string readAll();
  std::vector<uint8_t> readAllBytes();
  size_t read(uint8_t *data, size_t size);

  bool write(std::string_view data);
  bool write(const uint8_t *data, size_t size);
  bool write(const std::vector<uint8_t> &data);
  bool flush();

  bool seek(uint64_t position);
  uint64_t position();
  uint64_t size() const;
  bool atEnd();

  std::string errorString() const;

  static bool exists(const std::string &path);
  static bool isFile(const std::string &path);
  static bool isDirectory(const std::string &path);
  static uint64_t size(const std::string &path);
  static bool remove(const std::string &path);
  // Recursively delete a file or directory (permanent).
  static bool removeAll(const std::string &path);
  // Move a file or directory to the OS trash/recycle bin (recoverable).
  static bool moveToTrash(const std::string &path);
  static bool rename(const std::string &from, const std::string &to);
  static bool copy(const std::string &from, const std::string &to,
                   bool overwrite = true);
  // Write `text`, unless the file already says exactly that.
  //
  // A generated file that is rewritten identically still counts as changed to
  // everything watching it: a compiler rebuilds, a language server rescans, a
  // file watcher fires. True when the file ends up with the contents, whether
  // or not anything was written.
  static bool writeTextIfChanged(const std::string &path,
                                 const std::string &text);

  // The path with the date and time it is now in place of the {} in it, and a
  // number after that should there be a file of the same second: so that every
  // take is kept. One without {} as it is.
  static std::string nameOfTake(const std::string &path);

  // The files under a folder, all the way down, in no order; none when it is
  // not there. In an exported project also those that are packed.
  static std::vector<std::string> list(const std::string &folder);

  static bool makeDir(const std::string &path);
  static bool makePath(const std::string &path);
  static std::string resolvePath(const std::string &path);

private:
  std::ios::openmode toStdMode(OpenMode mode) const;
  bool openPacked();
  size_t readPacked(uint8_t *data, size_t size);
  void setError(std::string error);
  void clearError();

  std::string _path;
  mutable std::fstream _stream;
  // In place of the stream: what a file that is in a pack holds, and where in
  // it the next read begins.
  std::optional<std::vector<uint8_t>> _packed;
  size_t _packedAt = 0;
  OpenMode _mode = NotOpen;
  std::string _error;
};

inline PhFile::OpenMode operator|(PhFile::OpenMode a, PhFile::OpenMode b) {
  return static_cast<PhFile::OpenMode>(static_cast<uint32_t>(a) |
                                       static_cast<uint32_t>(b));
}

inline PhFile::OpenMode operator&(PhFile::OpenMode a, PhFile::OpenMode b) {
  return static_cast<PhFile::OpenMode>(static_cast<uint32_t>(a) &
                                       static_cast<uint32_t>(b));
}
