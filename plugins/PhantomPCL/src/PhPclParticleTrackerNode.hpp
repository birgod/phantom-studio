#pragma once

#include "PhPclAsyncNode.hpp"
#include "PhPclSegmentation.hpp"

// Where a shape is in each cloud (PCL's KLD-adaptive particle filter): give it
// the shape as `reference` -- cut out of a cloud where it stood, so it starts
// there -- and the clouds to follow it through as `pointCloud`. `position` is
// where its centre is now and `rotation` how it has turned since (Euler
// degrees, as the property panel has them); `pointCloud` out is the reference
// where it was found and `particles` the poses it is weighing. `reset` starts
// again from the reference.
class PhPclParticleTrackerNode : public PhPclAsyncNode {
public:
  PhPclParticleTrackerNode();
  ~PhPclParticleTrackerNode() override;

  PhPcl::ParticleTrackerSettings settings;

protected:
  bool snapshot(const std::shared_ptr<const PhPointCloud> &cloud) override;
  bool wantsRun() override;
  void compute() override;
  void adopt() override;
  void publish() override;
  void clear() override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
