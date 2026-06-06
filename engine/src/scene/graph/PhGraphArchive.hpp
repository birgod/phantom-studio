#pragma once

#include "PhApi.hpp"
#include "PhArchive.hpp"
#include <memory>
#include <string>

class PhGraphScene;
class PhGraphNode;
class PhAssetServer;

// Reflection-driven (de)serialization of node graphs. Mirrors PhScene2dArchive:
// per-type data via reflection, graph structure (ports + connections) walked
// explicitly. A single node (with its ports) doubles as the prefab unit.
class PH_API PhGraphArchive {
public:
  static PhArchive saveNode(const PhGraphNode &node);
  static std::shared_ptr<PhGraphNode> createNode(const PhArchive &node);

  static bool savePrefab(const PhGraphNode &node, const std::string &path);
  static std::shared_ptr<PhGraphNode> loadPrefab(const std::string &path);

  static PhArchive saveScene(const PhGraphScene &scene);
  static bool loadScene(PhGraphScene &scene, const PhArchive &node,
                        PhAssetServer *as = nullptr);

  static bool saveToFile(const PhGraphScene &scene, const std::string &path);
  static bool loadFromFile(PhGraphScene &scene, const std::string &path,
                           PhAssetServer *as = nullptr);
};
