#pragma once

#include "codec/PhCodecRegistry.hpp"
#include "reflection/PhApi.hpp"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

class PhNode3d;

// How the writing of a scene to a file went.
struct PhSceneExport3d {
  bool done = false;
  std::string error;
  // What the scene has and the file has not, for people to read: "2
  // TextComponent3d".
  std::vector<std::string> leftOut;
  // What else to know of it, for people: how many frames a second it has.
  std::string note;

  // What is still to be done where it takes long, on any thread and while the
  // scene goes on: nothing is written before. Told how far it is, 0 to 1;
  // false from that gives it up, and leaves nothing behind.
  using Progress = std::function<bool(float)>;
  std::function<PhSceneExport3d(const Progress &)> rest;
};

// Writes a scene, or a part of one, to a file other programs open: the
// counterpart of PhFileImporter3dInterface, found the same way, by the file's
// extension among the types that have this for their base.
class PH_API PhSceneExporter3dInterface {
public:
  virtual ~PhSceneExporter3dInterface() = default;

  virtual const char *name() const = 0; // as people know it ("USD")
  // Lowercase extensions without the dot, the one to offer first.
  virtual const std::vector<std::string> &extensions() const = 0;
  // `root` and what is under it as it stands now, where it is in its scene; of
  // a scene's own root, what is under it. On the scene's thread. `path` takes
  // virtual prefixes, and what is there is replaced. ⚠️ Not over until `rest`,
  // where there is one, has been called too.
  virtual PhSceneExport3d write(const PhNode3d &root,
                                const std::string &path) = 0;
};

PH_API PhCodecRegistry<PhSceneExporter3dInterface> &PhSceneExporters3d();
// The exporter that writes this extension (with or without the dot, any case),
// or null.
PH_API PhSceneExporter3dInterface *
PhSceneExporter3dForExtension(std::string_view extension);
