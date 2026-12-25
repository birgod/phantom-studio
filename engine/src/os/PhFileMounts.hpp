#pragma once

#include "reflection/PhApi.hpp"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class PhFilePack;

// Folders that are made of three: what a pack holds, what is really there, and
// on top of both what has been written since, which is kept elsewhere. An
// exported project is one, so that its files are as they were shipped wherever
// it is installed and whoever runs it.
//
// PhFilePath::resolve and PhFile know of these, so that code which goes
// through them works on such a folder as on any other. The file system does
// not: a packed file is not there for std::filesystem, nor for a library that
// opens a path by itself.
class PH_API PhFileMounts {
public:
  static void mount(const std::filesystem::path &folder,
                    std::shared_ptr<const PhFilePack> pack,
                    std::filesystem::path written);
  static void clear();

  // Where `path` is to be read: as it is, or its written form. One that is
  // nowhere is about to be made, and named where it may be.
  static std::filesystem::path toRead(const std::filesystem::path &path);
  // Where it is to be written.
  static std::filesystem::path toWrite(const std::filesystem::path &path);
  // The other way about: a written file by the name it has in the folder, as
  // the file system names that.
  static std::filesystem::path toFolder(const std::filesystem::path &path);

  struct Packed {
    std::shared_ptr<const PhFilePack> pack;
    std::string name; // in it
  };
  // Of a path toRead() gave: whether that is in a pack, as a file or folder.
  static std::optional<Packed> packed(const std::filesystem::path &path);

  // The files under a folder, all the way down, by their names in the folder;
  // nothing when it is in none of these.
  static std::optional<std::vector<std::filesystem::path>>
  list(const std::filesystem::path &folder);
};
