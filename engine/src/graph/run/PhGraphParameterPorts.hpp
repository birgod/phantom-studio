#pragma once

#include "graph/PhGraphPort.hpp"
#include "graph/run/PhGraphDefinition.hpp"

#include <string>
#include <string_view>
#include <vector>

class PhGraphNode;

// The parameters a list of lines declares, each name once.
std::vector<PhGraphParameter>
phGraphParameters(const std::vector<std::string> &lines);

// What becomes of a pin whose parameter is gone.
enum class PhAbsentPin {
  Remove,
  // It stays while something is wired to it, for the wire to be seen and
  // moved rather than vanish.
  KeepWired,
  Keep,
};

// Makes a parameter's type that of a pin of the node: in a graph that is made
// into a shader (PhGraph::family) numbers are told apart by how many they are.
std::string phPinTypeIn(const PhGraphNode &node, const std::string &type);

// Makes the node's pins of one side the parameters, beside the `fixed` ones it
// has anyway: one whose name stays keeps its wires. Returns the names of the
// absent ones kept.
std::vector<std::string>
phSyncParameterPorts(PhGraphNode &node, PhGraphPortDirection direction,
                     const std::vector<PhGraphParameter> &parameters,
                     const std::vector<std::string_view> &fixed,
                     PhAbsentPin absent = PhAbsentPin::Remove);
