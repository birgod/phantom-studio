#pragma once

#include "os/PhFileWatcher.hpp" // PhFileChange, PhFileEvent
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// What is in a folder, and what comes into it, changes and goes: looked at
// again and again from a thread of its own, so that a slow disk or a share on
// the network holds up nobody.
//
// A file is there once it is whole: one still being copied is not told of until
// it has stopped growing and can be read. Hidden files are passed over, and
// those a browser is still downloading. A folder that cannot be read has not
// been emptied: what was in it stays until it can be read again.
class PH_API PhFolderWatch {
public:
  // More than this is a disk, chosen by mistake.
  static constexpr size_t MostFiles = 100000;

  struct Settings {
    std::string path; // as PhFilePath resolves it
    // Names with * and ?, any of them, whatever their case; none is every one.
    std::vector<std::string> patterns;
    std::vector<std::string> extensions; // in lower case, without the dot
    bool subfolders = false;
    // Whether what is there at the start is told as Created too.
    bool tellExisting = false;
    bool operator==(const Settings &) const = default;
  };
  struct File {
    std::string path; // assets://... for one of the project's, else absolute
    std::uintmax_t size = 0;
    std::filesystem::file_time_type changed{};
  };
  struct Listing {
    std::vector<File> files; // by their paths, photo2 before photo10
    bool wasRead = false;    // at least once
    std::string error;       // why it cannot be read now
    bool isTooMany = false;  // and only some are here
  };

  explicit PhFolderWatch(Settings settings);
  ~PhFolderWatch();

  PhFolderWatch(const PhFolderWatch &) = delete;
  PhFolderWatch &operator=(const PhFolderWatch &) = delete;

  // Another one whenever anything in it is another. Never null.
  std::shared_ptr<const Listing> listing() const;
  // What happened since the last call, in its order; of files that came
  // together, the one written first is first.
  std::vector<PhFileEvent> poll();

  static bool matches(std::string_view name, std::string_view pattern);
  // How a person puts them in order: numbers by what they are, letters
  // whatever their case.
  static bool comesBefore(std::string_view a, std::string_view b);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
