#pragma once

#include "core/PhNode.hpp"
#include "scene/PhTreeRoster.hpp"

#include <cstdint>

class PhScene;
class PhSceneNode;

// The passes a step makes over the tree of a scene, as PhNode's own from its
// root (updateNode, updateNodeContent, nodeHasLiveContent), but by a list of
// those that do something there (PhNode::answersTo): in a scene of thousands
// that is a few, and the rest cost nothing.
//
// In document order. Each is asked as its turn comes whether it runs, so what
// one switches off has no turn any more; what comes meanwhile has its turn
// after the rest, and what comes in that turn, in the next step.
class PhTreePasses {
public:
  void update(const PhScene &scene, double deltaTime) const;
  void updateContent(const PhScene &scene) const;
  bool hasLiveContent(const PhScene &scene) const;

private:
  template <PhNode::Pass kPass, typename Visit>
  void each(const PhScene &scene, const Visit &visit) const;

  PhTreeRoster _all;
};
