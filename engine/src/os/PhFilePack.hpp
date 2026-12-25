#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct PhPackKey;

// Many files in one, each read as if it were there by itself: what an exported
// project is shipped as (PhFileMounts puts it where the project was). Names
// are relative, with '/', in UTF-8.
//
// A file is stored in chunks that are compressed each on its own, where that
// makes them smaller, so that a part of a long one can be had without the
// rest. Read from any thread.
//
// One made with a key is encrypted, the names in it too, and opens only with
// that key.
class PH_API PhFilePack {
public:
  // Null, and why in `error`, when it is not there, none, or damaged, or when
  // `key` is not the one it needs. One that needs none opens with any.
  static std::shared_ptr<const PhFilePack>
  open(const std::filesystem::path &file, std::string *error = nullptr,
       const PhPackKey *key = nullptr);
  // Whether it is one that needs a key.
  static bool isEncrypted(const std::filesystem::path &file);

  ~PhFilePack();
  PhFilePack(const PhFilePack &) = delete;
  PhFilePack &operator=(const PhFilePack &) = delete;

  // As the platform's own file system would find them: on Windows and macOS a
  // name is itself in any case.
  bool has(std::string_view name) const;
  // Whether something is in it under `name`; "" is the pack itself.
  bool isFolder(std::string_view name) const;
  uint64_t size(std::string_view name) const;
  // The whole file; nothing when it is not in here or damaged.
  std::optional<std::vector<uint8_t>> read(std::string_view name) const;
  // Sorted by name.
  std::vector<std::string> files() const;

private:
  struct Impl;
  explicit PhFilePack(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> _impl;
};

// Makes one. Nothing is under its name until finish(), which is false when
// anything failed before.
class PH_API PhFilePackWriter {
public:
  explicit PhFilePackWriter(std::filesystem::path file,
                            const PhPackKey *key = nullptr);
  ~PhFilePackWriter();
  PhFilePackWriter(const PhFilePackWriter &) = delete;
  PhFilePackWriter &operator=(const PhFilePackWriter &) = delete;

  bool add(const std::string &name, const std::filesystem::path &source);
  bool add(const std::string &name, const std::vector<uint8_t> &bytes);
  bool finish();
  const std::string &error() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
