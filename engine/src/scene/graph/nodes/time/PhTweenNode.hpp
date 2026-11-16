#pragma once

#include "math/PhTween.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <cstdint>
#include <memory>

class PH_API PhTweenNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTweenNode();
  ~PhTweenNode() override;

  double durationSeconds() const;
  void setDurationSeconds(double seconds);

  PhTweenEasing easing() const;
  void setEasing(PhTweenEasing easing);

  bool running() const;
  double progress() const;
  double lastValue() const;
  uint64_t pulseCount() const;
  uint64_t finishedCount() const;

  void process() override;
  bool needsGraphTick() const override;

protected:
  void onStart() override;
  void onUpdate(double deltaTime) override;
};
