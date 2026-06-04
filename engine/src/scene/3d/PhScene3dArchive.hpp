#pragma once

#include "PhApi.hpp"
#include "PhArchive.hpp"
#include <string>

class PhScene3d;
class PhNode3d;
class PhResourceServer;
class PhAssetServer;

// Reflection-driven (de)serialization of 3D scenes. All per-type data flows
// through reflection; only the node-graph structure (transform / components /
// children) is walked explicitly here. The node-subtree form is the prefab
// unit: saveNode/createNode round-trip any node and its descendants.
class PH_API PhScene3dArchive {
public:
  static PhArchive saveNode(const PhNode3d &node);
  static PhNode3d *createNode(const PhArchive &node);

  static PhArchive saveScene(const PhScene3d &scene);
  static bool loadScene(PhScene3d &scene, const PhArchive &node,
                        PhResourceServer *rs = nullptr,
                        PhAssetServer *as = nullptr);

  static bool saveToFile(const PhScene3d &scene, const std::string &path);
  static bool loadFromFile(PhScene3d &scene, const std::string &path,
                           PhResourceServer *rs = nullptr,
                           PhAssetServer *as = nullptr);
};
