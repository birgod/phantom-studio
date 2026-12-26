#pragma once

#include "core/PhRef.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PhAnimationClipResource;

// Plays an animation clip inside a node graph and outputs what one of its
// tracks has there: a number, a vector, a rotation, as the property it was
// keyed on takes it, so it goes straight into a Set Property. Advances its own
// playhead on graph update, or goes by a "time" input that is wired.
// (To have a clip move the nodes it was made for, tell their Animation
// component: PhAnimationHost::playClip.)
class PH_API PhAnimationNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAnimationNode();
  ~PhAnimationNode() override;

  PhRef<PhAnimationClipResource> clip() const;
  void setClip(PhRef<PhAnimationClipResource> clip);
  // The path of the track that is output; empty is the first.
  const std::string &track() const;
  void setTrack(const std::string &path);
  std::string trackOptions() const;

  bool autoPlay() const;
  void setAutoPlay(bool autoPlay);
  double speed() const;
  void setSpeed(double speed);

  bool running() const;
  double time() const;

  void process() override;
  bool needsGraphTick() const override;

protected:
  void onStart() override;
  void onUpdate(double deltaTime) override;
};
