#pragma once

#include "PhApi.hpp"
#include "PhGraphNode.hpp"
#include <memory>
#include <string>

struct PhAgentObservationState;

// Something an Agent sees: wire a sensor, a camera frame or any value into
// `value` and this node's `agent` input to an Agent's `agent` output. The
// agent is shown it at the start of every run -- under the node's name, with
// its description -- and can read it again mid-run (read_observations). An
// image goes to the model as a picture.
class PH_API PhAgentObservationNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAgentObservationNode();
  ~PhAgentObservationNode() override;

  const std::string &description() const;
  void setDescription(const std::string &description);

  // For the agent it is wired to.
  std::shared_ptr<PhAgentObservationState> state() const;
  // Puts the node's name, description and value in its state (graph thread).
  void syncState();
  // Grows each time the value changes (what the agent's OnChange mode reads).
  uint64_t revision() const;

  void process() override;
};
