#pragma once

#include "codec/PhCodecRegistry.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

class PhDropServer;
class PhNode3d;
struct PhDropPayload;

// A whole file made into a scene subtree when it is dropped into a 3D scene (a
// MuJoCo MJCF, a URDF robot): the drop-time counterpart of PhAssetImporter,
// which makes assets of a file. Chosen by the file's extension, so it is a
// codec: discovered through reflection, and a plugin only writes the class.
//
//   PH_REGISTRATION {
//     PhType<PhUrdfImporter>("UrdfImporter")
//         .constructor<>()
//         .base_class<PhFileImporter3dInterface>();
//   }
class PH_API PhFileImporter3dInterface {
public:
  virtual ~PhFileImporter3dInterface() = default;

  virtual const char *name() const = 0;
  // Lowercase extensions without the dot ("urdf").
  virtual const std::vector<std::string> &extensions() const = 0;
  // Reads payload.sourcePath; payload.path is the asset, when there is one,
  // whose published subresources the subtree can reference. Null when it
  // declines the file.
  virtual std::unique_ptr<PhNode3d> import(const PhDropPayload &payload,
                                           PhDropServer &drops) = 0;
};

PH_API PhCodecRegistry<PhFileImporter3dInterface> &PhFileImporters3d();
// The importer that takes this extension (with or without the dot, any case),
// or null.
PH_API PhFileImporter3dInterface *
PhFileImporter3dForExtension(std::string_view extension);
