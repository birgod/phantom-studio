#pragma once

#include "reflection/PhApi.hpp"
#include "serialization/PhArchive.hpp"

#include <memory>
#include <string>

class PhGraph;
class PhGraphNode;
class PhContainerNode;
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
  static void fillGroup(PhContainerNode &group, const PhArchive &graph);

  // A graph's own values, its nodes and its wires; loading puts them in
  // place of what it had.
  static PhArchive saveGraph(const PhGraph &graph);
  static bool loadGraph(PhGraph &graph, const PhArchive &archive,
                        PhAssetServer *as = nullptr);

  // What a graph's file at `path` is written in.
  static PhArchive::Format formatFor(const std::string &path);
};
