#pragma once

#include "core/PhNode.hpp"
#include "scene/PhTreeRoster.hpp"

#include <array>
#include <cstddef>
#include <memory>
#include <mutex>

class PhScene;
class PhSceneNode;

// The passes a step makes over the tree of a scene, as PhNode's own from its
// root (updateNode, updateNodeContent, nodeHasLiveContent), but by a list of
// those that do something there (PhNode::answersTo): in a scene of thousands
// that is a few, and the rest cost nothing.
//
// In document order. Which of them run is kept from step to step, for as long
// as nothing was switched, came or went. Once something was, each is asked as
// its turn comes, so what one switches off has no turn any more; what comes
// meanwhile has its turn after the rest, and what comes in that turn, in the
// next step.
class PhTreePasses {
public:
  void update(const PhScene &scene, double deltaTime) const;
  void updateContent(const PhScene &scene) const;
  bool hasLiveContent(const PhScene &scene) const;

private:
  template <PhNode::Pass kPass, typename Visit>
  void each(const PhScene &scene, const Visit &visit) const;

  // Of a pass, those that ran the last time.
  struct Running;

  PhTreeRoster _all;
  mutable std::mutex _mutex; // of the following
  mutable std::array<std::shared_ptr<const Running>, 3> _running;
};
