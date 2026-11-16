#pragma once

#include "kinematics/PhKinematicModel.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>
#include <vector>

class PhTensor;

// What the kinematics nodes share: which robot, which of its links is the tip,
// and the order joints are spoken of in.
//
// The robot is a 3D node, the root of its joints (PhJointComponent3d, as an
// imported URDF has them), in whichever scene is open. Its kinematics are taken
// from there -- a copy, solved on the graph's own thread -- and asked for
// again every second, so a robot edited while the graph runs is solved as it
// is now (and one in a scene not yet open is found when it opens). Positions
// and rotations are in the robot node's frame.
//
// Coordinates travel as a tensor, element i for the joint `joints` names i-th
// ("shoulder_pan, shoulder_lift, elbow_flex"); empty is every joint that moves,
// in the robot's order. The same list an Actuator Array is given, so the two
// wire straight together. Radians, metres.
class PH_API PhKinematicsNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  ~PhKinematicsNode() override;

  const std::string &robot() const;
  void setRobot(const std::string &id);
  const std::string &tip() const;
  void setTip(const std::string &id);
  const std::string &joints() const;
  void setJoints(const std::string &names);

protected:
  PhKinematicsNode();

  // The robot's model, or null until it is here; why not, then, in problem().
  std::shared_ptr<const PhKinematicModel> model();
  const std::string &problem() const;
  // Goes up whenever the model, the tip or the joint list changes.
  uint64_t modelRevision() const;
  // The tip's index in the model's joints, -1 when it is not among them.
  int tipLink() const;

  // `coordinates` with the elements a tensor in `joints` order gives written
  // over it. NaN and missing elements leave theirs as they were.
  void readCoordinates(const PhTensor &tensor,
                       std::vector<double> &coordinates) const;
  // The tensor in `joints` order; NaN for a name the robot has no joint of.
  std::shared_ptr<PhTensor>
  coordinatesTensor(const std::vector<double> &coordinates) const;

  void onStart() override;
};
