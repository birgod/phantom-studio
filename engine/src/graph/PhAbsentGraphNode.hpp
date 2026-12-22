#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"
#include "serialization/PhArchive.hpp"

#include <string>

// A saved node whose type nothing registers: its plugin is turned off for the
// project, or not installed. It stands where the node was, with the node's
// pins, so its wires stay; it does nothing when the graph runs; and it is
// saved as the file had it, where it sits now (PhGraphArchive). Once the plugin
// is on, the node takes its place again (PhGraphArchive::reviveAbsentNodes).
//
// Never made by name: nothing offers it as a kind of node to add.
class PH_API PhAbsentGraphNode : public PhGraphNode {
public:
  explicit PhAbsentGraphNode(PhArchive archive);

  // The node as the file had it: __type, id and every value.
  const PhArchive &archive() const { return _archive; }
  // The type the file names, which no loaded plugin registers.
  std::string absentType() const;

  void process() override {}

private:
  PhArchive _archive;
};
