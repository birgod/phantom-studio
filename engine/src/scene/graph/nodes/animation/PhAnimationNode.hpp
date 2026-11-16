#pragma once

#include "animation/PhAnimationClip.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

// Plays an embedded animation clip inside a node graph and outputs the sampled
// value of one track. The value port carries the track's composed PhVariant
// (number or vector), so it flows straight into e.g. PhSetPropertyNode to drive
// any reflected property. Advances its own playhead on graph update, or samples
// an external "time" input when one is connected.
class PH_API PhAnimationNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAnimationNode();
  ~PhAnimationNode() override;

  const PhAnimationClip &clip() const;
  PhAnimationClip getClip() const;
  void setClip(PhAnimationClip clip);

  bool autoPlay() const;
  void setAutoPlay(bool autoPlay);
  bool loop() const;
  void setLoop(bool loop);
  double speed() const;
  void setSpeed(double speed);
  int trackIndex() const;
  void setTrackIndex(int index);

  bool running() const;
  double time() const;

  void process() override;
  bool needsGraphTick() const override;

protected:
  void onStart() override;
  void onUpdate(double deltaTime) override;
};
