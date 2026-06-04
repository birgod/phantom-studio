#pragma once

#include "PhApi.hpp"
#include "PhArchive.hpp"
#include <string>

class PhScene2d;
class PhNode2d;
class PhAssetServer;

// Reflection-driven (de)serialization of 2D scenes. Mirrors PhScene3dArchive:
// per-type data via reflection, node-graph structure walked explicitly, and
// the node-subtree form doubles as the prefab unit.
class PH_API PhScene2dArchive {
public:
  static PhArchive saveNode(const PhNode2d &node);
  static PhNode2d *createNode(const PhArchive &node);

  // Prefab file I/O: a prefab is just a node subtree on disk.
  static bool savePrefab(const PhNode2d &node, const std::string &path);
  static PhNode2d *loadPrefab(const std::string &path);

  static PhArchive saveScene(const PhScene2d &scene);
  static bool loadScene(PhScene2d &scene, const PhArchive &node,
                        PhAssetServer *as = nullptr);

  static bool saveToFile(const PhScene2d &scene, const std::string &path);
  static bool loadFromFile(PhScene2d &scene, const std::string &path,
                           PhAssetServer *as = nullptr);
};
