#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"
#include "scene/graph/nodes/ai/PhAgentLinks.hpp"

#include <memory>
#include <string>

// Something an Agent does: wire this node's `agent` input to an Agent's
// `agent` output and `value` to what it drives -- a motor, a light, a
// switcher's index. The agent sets it with its set_outputs tool, under the
// node's name; each set puts the value out and fires `changed`.
//
// A dead man's switch for a robot: with `hold` the value goes back to the
// default when the agent has not set it for that long, and an Agent whose
// onFailure is Reset puts it back when its run fails.
class PH_API PhAgentActionNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAgentActionNode();
  ~PhAgentActionNode() override;

  const std::string &description() const;
  void setDescription(const std::string &description);
  PhAgentValueType valueType() const;
  void setValueType(PhAgentValueType type);
  // What is put out at start, and when the value goes back. Written as the
  // value is (a number, true, text, JSON).
  const std::string &defaultValue() const;
  void setDefaultValue(const std::string &value);
  double hold() const; // seconds; 0 keeps the last value
  void setHold(double seconds);

  // For the agent it is wired to.
  std::shared_ptr<PhAgentActionState> state() const;
  // Puts the node's name, description and type in its state (graph thread).
  void syncState();

  void process() override;

protected:
  void onStart() override;
};
