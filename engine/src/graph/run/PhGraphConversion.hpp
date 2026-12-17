#pragma once

#include "reflection/PhApi.hpp"
#include "serialization/PhArchive.hpp"

#include <map>
#include <memory>
#include <string>

class PhForEachNode;
class PhGraphReferenceNode;
class PhGroupNode;

// The contents of a graph that is a node, as a group that has them for its own:
// same pins, the same nodes under ids of their own. Null when there are none
// to have, for the reason phWhyNotUnpack gives.
PH_API std::string phWhyNotUnpack(const PhGraphReferenceNode &part);
PH_API std::shared_ptr<PhGroupNode>
phUnpackGraph(const PhGraphReferenceNode &part);

// The group as a For Each with a copy of its contents: its pulse starts it, the
// input that is a list, or the only one, has the items, and the only output the
// results; the others stay. `pins` gets its pins' names by the group's, inputs
// and outputs apart.
struct PhForEachPins {
  std::map<std::string, std::string> inputs;
  std::map<std::string, std::string> outputs;
};
PH_API std::shared_ptr<PhForEachNode> phForEachOf(const PhGroupNode &group,
                                                  PhForEachPins &pins);

// The group as a graph of its own: its contents, with a Graph Input and Output
// in place of its pins. A State's are a Task graph's as they are; a State
// Machine is put in one.
PH_API PhArchive phExtractGraph(const PhGroupNode &group);

// Why no graph asset can be made there; empty when one can.
PH_API std::string phWhyNotCreateGraphAsset(const std::string &assetPath);

// Makes a node graph asset that holds `graph`; returns its id, empty when it
// could not be written.
PH_API std::string phCreateGraphAsset(const std::string &assetPath,
                                      const PhArchive &graph);
