#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>

struct PhAgentObservationState;
enum class PhAgentObservationShown;

// Something an Agent sees: wire a sensor, a camera frame or any value into
// `value` and this node's `agent` input to an Agent's `agent` output. The
// agent is shown it at the start of every run -- under the node's name, with
// its description -- and can read it again mid-run (read_observations). An
// image goes to the model as a picture.
//
// A picture is the costly kind: `shown` OnRequest only names it, and the
// agent looks when it needs to; `maxImageSize` sends it smaller; and a camera,
// which changes every frame, should not have `wakesAgent` wake an OnChange
// agent.
class PH_API PhAgentObservationNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAgentObservationNode();
  ~PhAgentObservationNode() override;

  const std::string &description() const;
  void setDescription(const std::string &description);
  PhAgentObservationShown shown() const;
  void setShown(PhAgentObservationShown shown);
  // Longest side a picture is sent at; 0 = as large as a model takes.
  int maxImageSize() const;
  void setMaxImageSize(int pixels);
  // Whether a change of it runs an OnChange agent.
  bool wakesAgent() const;
  void setWakesAgent(bool wakes);

  // For the agent it is wired to.
  std::shared_ptr<PhAgentObservationState> state() const;
  // Puts the node's name, description and value in its state (graph thread).
  void syncState();
  // Grows each time the value changes (what the agent's OnChange mode reads).
  uint64_t revision() const;

  void process() override;
};
