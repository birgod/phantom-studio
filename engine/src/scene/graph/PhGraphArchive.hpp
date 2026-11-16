#pragma once

#include "reflection/PhApi.hpp"
#include "serialization/PhArchive.hpp"

#include <memory>
#include <string>

class PhGraphScene;
class PhGraphNode;
class PhAssetServer;

// Reflection-driven (de)serialization of node graphs. Mirrors
// PhSceneCompositeArchive: per-type data via reflection, graph structure (ports
// + connections) walked explicitly. A single node (with its ports) doubles as
// the prefab unit.
class PH_API PhGraphArchive {
public:
  static PhArchive saveNode(const PhGraphNode &node);
  static std::shared_ptr<PhGraphNode> createNode(const PhArchive &node);
  // Like createNode but regenerates every id first, so the same archive can be
  // instantiated repeatedly (prefab / group asset reuse) without collisions.
  static std::shared_ptr<PhGraphNode> instantiateNode(const PhArchive &node);

  static bool savePrefab(const PhGraphNode &node, const std::string &path);
  static std::shared_ptr<PhGraphNode> loadPrefab(const std::string &path);
  // Load a prefab as a fresh instance (new ids). Use for drops / duplication.
  static std::shared_ptr<PhGraphNode>
  instantiatePrefab(const std::string &path);

  static PhArchive saveScene(const PhGraphScene &scene);
  static bool loadScene(PhGraphScene &scene, const PhArchive &node,
                        PhAssetServer *as = nullptr);

  static bool saveToFile(const PhGraphScene &scene, const std::string &path);
  static bool loadFromFile(PhGraphScene &scene, const std::string &path,
                           PhAssetServer *as = nullptr);
};
