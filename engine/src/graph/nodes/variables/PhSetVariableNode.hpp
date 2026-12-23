#pragma once

#include "core/PhRef.hpp"
#include "graph/PhGraphNode.hpp"
#include "math/PhTween.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PhVariablesResource;

// Sets a variable of a Variables asset when triggered, for every scene, at
// once or over `duration`. `done` comes as it has got there; a trigger
// meanwhile starts out from where it is, and `done` then comes once, for the
// last.
class PH_API PhSetVariableNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSetVariableNode();
  ~PhSetVariableNode() override;

  PhRef<PhVariablesResource> variables() const;
  void setVariables(PhRef<PhVariablesResource> variables);
  const std::string &variable() const;
  void setVariable(const std::string &name);
  // The asset's variables, for `variable` to choose from.
  std::string variableOptions() const;

  double duration() const;
  void setDuration(double seconds);
  PhTweenEasing easing() const;
  void setEasing(PhTweenEasing easing);

  void process() override;
  bool needsGraphTick() const override;
  std::string failureMessage() const override;

protected:
  void onStart() override;
  void onStop() override;

private:
  void follow();
};
