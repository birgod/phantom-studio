#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/nodes/flow/PhStateNode.hpp"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

// States, one at a time. What is in it runs as a State's contents do; the Tasks
// in it -- States, Task graphs, State Machines -- are its states, and a wire to
// one's "start" is a way into it: from the Graph Input's "started" the first,
// from a state's "done", "failed" or a pulse its Graph Output adds the next,
// and from a pulse the Graph Input declares one from any state.
//
// A state that is started while another goes on waits for that one to clean
// up: two never move the same arm at once. Of the ways taken in one step one
// from outside counts, or else the first; of those taken while it waits, the
// last.
class PH_API PhStateMachineNode : public PhStateNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhStateMachineNode();
  ~PhStateMachineNode() override;

  // The name of the state going on, or cleaning up; empty when none.
  std::string currentState() const;

protected:
  std::vector<std::string_view> runOutputs() const override;
  bool admits(PhGraphTaskNode &part) override;
  void stepped() override;
  void ended() override;

private:
  PhGraphTaskNode *goingState() const;
  // Whether the pulse that starts `part` came in through the Graph Input.
  bool fromOutside(const PhGraphTaskNode &part) const;
};
