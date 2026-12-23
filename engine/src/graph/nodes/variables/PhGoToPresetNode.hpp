#pragma once

#include "core/PhRef.hpp"
#include "graph/PhGraphNode.hpp"
#include "math/PhTween.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PhVariablesPresetResource;

// Goes to a Variables Preset when triggered, for every scene, at once or over
// `duration`. `done` comes when that is over, also when all there was to change
// had changed at once: what follows it keeps the time of the show. A trigger
// meanwhile starts out from where the variables are, and `done` then comes
// once, for the last.
class PH_API PhGoToPresetNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGoToPresetNode();
  ~PhGoToPresetNode() override;

  PhRef<PhVariablesPresetResource> preset() const;
  void setPreset(PhRef<PhVariablesPresetResource> preset);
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
};
