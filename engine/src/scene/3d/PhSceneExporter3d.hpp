#pragma once

#include "codec/PhCodecRegistry.hpp"
#include "reflection/PhApi.hpp"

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
  // virtual prefixes, and what is there is replaced.
  virtual PhSceneExport3d write(const PhNode3d &root,
                                const std::string &path) = 0;
};

PH_API PhCodecRegistry<PhSceneExporter3dInterface> &PhSceneExporters3d();
// The exporter that writes this extension (with or without the dot, any case),
// or null.
PH_API PhSceneExporter3dInterface *
PhSceneExporter3dForExtension(std::string_view extension);
