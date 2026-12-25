#pragma once

#include "graph/run/PhGraphDefinition.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <string>

// The project's Graphs as their models have them -- an open one's with its
// unsaved edits, the rest as their files say -- each read once for everything
// that is one of it: the nodes in open graphs, the runs. So are the functions
// shader graphs share (PhGraphDefinition::family). A Graph is named by its
// asset: its id, or its path.
class PH_API PhGraphLibrary {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGraphLibrary();
  ~PhGraphLibrary();

  // The graph, as it was read last: from memory on any thread once it has been
  // asked for, and before that on a thread that may ask the asset server. One
  // with an `error` when there is none.
  std::shared_ptr<const PhGraphDefinition> find(const std::string &graph);
  // The same, read again first when its file changed, or one it has as a part.
  std::shared_ptr<const PhGraphDefinition> latest(const std::string &graph);
  // Whether latest() would read nothing. Any thread.
  bool isCurrent(const std::string &graph) const;
  // Goes up whenever the graph or a part of it, at any depth, is read again:
  // what has the same stamp would be built the same.
  uint64_t stampOf(const std::string &graph);

  // Reads again what changed (a model, a file) and, with `moved`, finds every
  // graph's file anew. The engine's thread. True when anything is different.
  bool refresh(bool moved);
  // Goes up with every graph read again.
  uint64_t revision() const;
  void clear();

  // What a node set from one graph to another is to be named: the graph's name,
  // unless someone gave it another. `unnamed` is what its kind is called.
  std::string nameFor(const std::string &name, const std::string &unnamed,
                      const std::string &former, const std::string &chosen);

  // The project's graphs that can be a node of one of this family
  // (PhGraph::family) as choices for a property: "id\tname" lines.
  static std::string choices(const std::string &family = {});
  // The kind of asset they are: a Graph, or a part of shaders.
  static const char *assetTypeFor(const std::string &family);
};
