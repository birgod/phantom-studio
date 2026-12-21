#include "graph/PhAbsentGraphNode.hpp"

#include "reflection/PhReflection.hpp"

#include <utility>

PhAbsentGraphNode::PhAbsentGraphNode(PhArchive archive)
    : _archive(std::move(archive)) {}

std::string PhAbsentGraphNode::absentType() const {
  return _archive.value("__type", std::string());
}

PH_REGISTRATION {
  // No constructor: it is only ever what a graph read in place of a node it
  // could not make, so it is not among the nodes to add.
  PhType<PhAbsentGraphNode>("AbsentGraphNode")
      .module("Graph")
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Label, "Absent")
      .typeMeta(PhMeta::Description,
                "A node of a plugin that is not loaded: its pins and wires "
                "stay, it does nothing, and it is saved as it was. Turn the "
                "plugin on in Settings > Plugins and open the graph again to "
                "get it back.")
      .readOnlyProperty("absentType", &PhAbsentGraphNode::absentType);
}
