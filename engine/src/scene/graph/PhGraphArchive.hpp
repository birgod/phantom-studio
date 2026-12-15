#pragma once

#include "reflection/PhApi.hpp"
#include "serialization/PhArchive.hpp"

#include <memory>
#include <string>

class PhGraphScene;
class PhGraphNode;
class PhGroupNode;
class PhAssetServer;

// Reflection-driven (de)serialization of node graphs. Mirrors
// PhSceneCompositeArchive: per-type data via reflection, graph structure (ports
// + connections) walked explicitly.
class PH_API PhGraphArchive {
public:
  static PhArchive saveNode(const PhGraphNode &node);
  static std::shared_ptr<PhGraphNode> createNode(const PhArchive &node);
  // Like createNode but regenerates every id first, so the same archive can be
  // instantiated repeatedly without collisions.
  static std::shared_ptr<PhGraphNode> instantiateNode(const PhArchive &node);
  // Puts the nodes and the wires of a graph's archive in the group, under the
  // ids the archive has.
  static void fillGroup(PhGroupNode &group, const PhArchive &graph);

  static PhArchive saveScene(const PhGraphScene &scene);
  static bool loadScene(PhGraphScene &scene, const PhArchive &node,
                        PhAssetServer *as = nullptr);

  static bool saveToFile(const PhGraphScene &scene, const std::string &path);
  static bool loadFromFile(PhGraphScene &scene, const std::string &path,
                           PhAssetServer *as = nullptr);
};
