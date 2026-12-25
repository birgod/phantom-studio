#pragma once

#include "reflection/PhApi.hpp"
#include "serialization/PhArchive.hpp"

#include <map>
#include <memory>
#include <string>
#include <vector>

class PhForEachNode;
class PhGraphPartNode;
class PhContainerNode;
class PhGroupNode;

// `name` as a line of a Graph Input or Output can declare it, numbered past
// those `taken`: a declaration ends its name at "(", "=" or ":".
PH_API std::string phDeclaredName(std::string name,
                                  const std::vector<std::string> &taken);

// The contents of a graph that is a node, as a Group that has them for its own
// and plays them as the node did: same pins, the same nodes under ids of their
// own. Null when there are none to have, for the reason phWhyNotUnpack gives.
PH_API std::string phWhyNotUnpack(const PhGraphPartNode &part);
PH_API std::shared_ptr<PhGroupNode> phUnpackGraph(const PhGraphPartNode &part);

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

// The Group or State Machine as a Graph of its own: a Group's contents as they
// are, a State Machine put in one. Empty for anything else.
PH_API PhArchive phExtractGraph(const PhContainerNode &group);

// Why no graph asset can be made there; empty when one can.
PH_API std::string phWhyNotCreateGraphAsset(const std::string &assetPath);

// Makes a node graph asset that holds `graph`, one that can be a node of graphs
// of this family (PhGraphLibrary::assetTypeFor); returns its id, empty when it
// could not be written.
PH_API std::string phCreateGraphAsset(const std::string &assetPath,
                                      const PhArchive &graph,
                                      const std::string &family = {});
