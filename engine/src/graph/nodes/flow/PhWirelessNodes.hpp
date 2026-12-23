#pragma once

#include "core/PhDiagnostic.hpp"
#include "graph/PhGraphNode.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

// What goes from a Send to the Receives of its name.
enum class PhWirelessKind {
  Value,
  Pulse,
  Signal, // sound; what several send is added up
  Notes,
};

// One end of a wire that is not drawn. It is a wire all the same: what steps
// the graph, and what makes its sound of it, put the wire there and leave the
// two ends out, so nothing is late for having come this way.
//
// The ends of one name find each other within a graph and its groups. What
// runs apart (a For Each, a Graph that is started) has names of its own, and so
// has each voice of a Voices for its sound: other graphs and scenes share a
// Variables asset.
class PH_API PhWirelessNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  ~PhWirelessNode() override;

  const std::string &channel() const;
  void setChannel(const std::string &name);
  // The names the other ends in reach of it have, one a line.
  std::string channelOptions() const;
  PhWirelessKind carries() const;
  void setCarries(PhWirelessKind kind);
  bool isSound() const;

  virtual bool sends() const = 0;
  // Where the drawn wires go into it, or come out of it.
  PhGraphPort *pin() const;

  // Whether there is another end, and only one where there can be no more.
  PhDiagnostic status() const;

protected:
  explicit PhWirelessNode(const std::string &name);
  void makePin();

private:
  std::vector<const PhWirelessNode *> inReach() const;
};

class PH_API PhSendNode : public PhWirelessNode {
public:
  PhSendNode();
  bool sends() const override { return true; }
};

class PH_API PhReceiveNode : public PhWirelessNode {
public:
  PhReceiveNode();
  bool sends() const override { return false; }
};

// The wires between those of `nodes`, which are in reach of each other: each
// output of a Receive with the inputs of the Sends it is fed by, in the order
// they are given in. Of values only the first one counts.
PH_API std::vector<
    std::pair<const PhWirelessNode *, std::vector<const PhWirelessNode *>>>
phWirelessLinks(std::span<PhGraphNode *const> nodes);
