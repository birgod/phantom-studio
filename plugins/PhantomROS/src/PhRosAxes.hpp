#pragma once

#include <math/PhMatrix.hpp>
#include <math/PhQuaternion.hpp>
#include <math/PhVector.hpp>

// ROS's frames are right handed with x forward, y left, z up (REP 103); a
// scene is left handed with x right, y up, z forward. Everything this plugin
// places in a scene -- a TF frame, a URDF link -- goes through these, so a
// robot model and the frames that move it agree.
//
// Scene x (right) is ROS -y (left), scene y (up) ROS z, scene z (forward) ROS
// x: a frame's forward becomes the node's +z (where a camera node looks), its
// up the node's +y. A mirror -- the two disagree on handedness -- so a pose is
// conjugated by it rather than multiplied, which leaves a proper rotation.
namespace PhRosAxes {

inline PhMatrix4f sceneFromRos() {
  PhMatrix4f m = PhMatrix4f::Zero();
  m(0, 1) = -1.0f;
  m(1, 2) = 1.0f;
  m(2, 0) = 1.0f;
  m(3, 3) = 1.0f;
  return m;
}

// A point or a direction.
inline PhVector3f point(const PhVector3f &ros) {
  return {-ros.y(), ros.z(), ros.x()};
}

// An axial vector -- a rotation axis, a torque -- says which way round is
// positive, and a mirror turns that over: it comes out negated, so a hinge
// keeps its sense.
inline PhVector3f axial(const PhVector3f &ros) { return -point(ros); }

// Lengths stated along a frame's axes (a box's size, an inertia diagonal)
// follow the axes, without their sign.
inline PhVector3f extents(const PhVector3f &ros) {
  return {ros.y(), ros.z(), ros.x()};
}

// The same turn about the mirrored axis.
inline PhQuaternionf rotation(const PhQuaternionf &ros) {
  const PhVector3f axis = axial({ros.x(), ros.y(), ros.z()});
  return {ros.w(), axis.x(), axis.y(), axis.z()};
}

// A pose in ROS's frames as a scene's local transform.
inline PhMatrix4f pose(const PhMatrix4f &ros) {
  const PhMatrix4f axes = sceneFromRos();
  return axes * ros * axes.transpose();
}

} // namespace PhRosAxes
