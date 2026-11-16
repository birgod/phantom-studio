#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/nodes/kinematics/PhKinematicsNode.hpp"

#include <memory>

// Where the tip is when the joints are at "joints" (an Actuator Array's
// "feedback", or an Inverse Kinematics answer): "position" and "rotation"
// (Euler degrees, as the property panel shows them) in the robot's frame.
// Joints the tensor does not give are at zero.
class PH_API PhForwardKinematicsNode : public PhKinematicsNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhForwardKinematicsNode();
  ~PhForwardKinematicsNode() override;

  void process() override;

protected:
  void onStart() override;
};
