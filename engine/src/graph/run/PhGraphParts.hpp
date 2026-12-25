#pragma once

#include "reflection/PhApi.hpp"
#include "serialization/PhArchive.hpp"

#include <string>
#include <unordered_map>
#include <vector>

class PhGraphLibrary;

// A graph's model with the graphs its Graph nodes are written in place: such a
// node is a Group of the same id and pins, for whoever makes something of the
// model where no other can be asked for.
struct PhInlinedGraph {
  PhArchive model;
  // The nodes that came with a part, by the ids they have here: the Graph node
  // of the graph itself that has them, and what is between, by its names.
  struct Origin {
    std::string node;
    std::string where; // "Swirl", "Swirl › Noise"
  };
  std::unordered_map<std::string, Origin> origins;
  // Every graph it has as a part, at any depth: what to follow.
  std::vector<std::string> parts;
};

// One that is not there, cannot be used or has itself inside it is a Group with
// nothing in it. The ids are the same each time.
PH_API PhInlinedGraph phInlineParts(PhArchive model, PhGraphLibrary &library);
