#pragma once

class PhSceneNode;

// What a component is that makes nodes under its own from something outside the
// scene -- a model's file -- and makes them again when that changes. They are
// not saved with the scene, and nobody picks one of them
// (PhNodeFlag::OfPrefab).
//
// On the thread of the scene.
class PhPartHolder {
public:
  virtual ~PhPartHolder() = default;

  // Whether it made `child`, a child of its node.
  virtual bool madeNode(const PhSceneNode &child) const = 0;
  // Makes them where they are not there, or not as they should be now.
  virtual void preparePart() = 0;
  // Before the component is taken off, for them to stay, the scene's own from
  // here on; and back, once it is on again.
  virtual void letPartGo() = 0;
  virtual void takePartBack() = 0;
};
