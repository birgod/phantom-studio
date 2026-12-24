#pragma once

#include "core/PhSubsystem.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>
#include <vector>

class PhImage;

// A prefab to be used in any project, with the assets it uses.
struct PH_API PhPart {
  std::string id; // its folder
  std::string name;
  std::string description;
  std::vector<std::string> tags;
  // Whether it is of 3D nodes, not of layers.
  bool is3d = false;
  // Of the user's own ones, which can be changed and removed.
  bool isOwn = false;
  std::string prefab;  // the file, in the library
  std::string picture; // empty for none
};

// The parts there are: those that come with the application (exe://library),
// and the user's own (user://parts).
//
// A part is a folder with a part.toml, a picture.png and its files: the prefab,
// and what that names, by an id or by a path in the project, and what these
// name in turn. Put into a project it is copied there, under assets://Parts, as
// is every file the project does not have yet; from then on it is the
// project's, and what becomes of the library is nothing to it.
//
// On the main thread.
class PH_API PhPartLibrary : public PhSubsystem {
public:
  PhPartLibrary();
  ~PhPartLibrary() override;
  bool initialize() override { return true; }
  void finalize() override {}

  // By their names. Read from the folders each time.
  std::vector<PhPart> parts() const;
  // What fits all the words, in a part's name, description and tags; upper and
  // lower case are the same.
  static bool fits(const PhPart &part, const std::string &words);

  // Makes a part of a prefab in the project; one of the user's of this name is
  // written anew. Its folder; empty, with `error`, when it cannot be.
  std::string save(const std::string &prefab, const std::string &name,
                   const std::string &description,
                   const std::vector<std::string> &tags, std::string &error);
  bool hasOwn(const std::string &name) const;
  // Into the trash.
  bool remove(const std::string &id);

  // Whether the path is of a part's prefab, here in the library.
  bool holds(const std::string &prefab) const;
  // Has the project hold the part, and returns the prefab's path there. Used
  // again it is the same one. Empty, with `error`, when it cannot be.
  std::string bring(const std::string &prefab, std::string &error);
};

// What a prefab looks like, `size` pixels wide and high; null when there is
// nothing to see. Draws, on the main thread.
PH_API std::shared_ptr<PhImage> phDrawPrefab(const std::string &path, int size);
