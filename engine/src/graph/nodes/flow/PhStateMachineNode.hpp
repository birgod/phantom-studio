#pragma once

#include "core/PhDiagnostic.hpp"
#include "graph/PhStartableNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

class PhGraphPort;

// States, one at a time. What is in it is its own and runs as an embedded
// Graph's contents do; the nodes in it that are started -- Graphs, State
// Machines -- are its states, and a wire to one's "start" is a way into it:
// from the Graph Input's "started" the first,
// from a state's "done", "failed" or a pulse its Graph Output adds the next,
// and from a pulse the Graph Input declares one from any state.
//
// A state that is started while another goes on waits for that one to clean
// up: two never move the same arm at once. Of the ways taken in one step one
// from outside counts, or else the first; of those taken while it waits, the
// last.
class PH_API PhStateMachineNode : public PhStartableNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhStateMachineNode();
  ~PhStateMachineNode() override;

  // The name of the state going on, or cleaning up; empty when none.
  std::string currentState() const;
  // Why it could not run as it is.
  PhDiagnostic status() const { return ownContentsStatus(); }

  const PhGraphSignature &signature() const override { return ownSignature(); }
  bool runsApart() const override { return true; }
  void process() override { processSession(); }
  // Read back, its pins are the file's: the declarations only tie them inside.
  void rebindInterface() override { declareOwnContents(PhAbsentPin::Keep); }
  // Out of what it is being read from, a Graph Input says nothing yet.
  void contentsDeclared() override;

protected:
  std::vector<std::string_view> runOutputs() const override;
  bool admits(PhStartableNode &part) override;
  void stepped() override;
  void ended() override;

private:
  PhStartableNode *goingState() const;
  // The pin whose pulse since the last step starts `part`: through the Graph
  // Input when it came from outside. Null when none is new.
  const PhGraphPort *wayIn(const PhStartableNode &part) const;
};
