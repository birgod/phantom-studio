#pragma once

#include "common/PhEditorApi.hpp"
#include <serialization/PhArchive.hpp>

#include <functional>
#include <optional>
#include <string>
#include <vector>

// What somebody keeps under names to have it in every project: a file each, in
// a folder of its kind under user://.
class PH_EDITOR_API PhNamedFiles {
public:
  struct File {
    std::string id; // where it is
    std::string name;
  };

  // `what` one of them is, for what is said where one cannot be kept.
  PhNamedFiles(std::string folder, std::string extension, std::string what);

  // Those that `isOne` takes, by their names. Read from the folder each time.
  std::vector<File>
  all(const std::function<bool(const PhArchive &)> &isOne) const;
  bool has(const std::string &name) const;
  // Nothing for a file that is none of these.
  std::optional<PhArchive> read(const std::string &id) const;
  // One of this name goes into the trash. Its id; empty, with `error`, when it
  // cannot be kept.
  std::string write(PhArchive document, const std::string &name,
                    std::string &error) const;
  // Into the trash.
  bool remove(const std::string &id) const;

private:
  std::string _folder, _extension, _what;
};