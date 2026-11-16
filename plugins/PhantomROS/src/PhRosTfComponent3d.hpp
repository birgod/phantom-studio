#pragma once

#include <core/PhDiagnostic.hpp>
#include <math/PhMatrix.hpp>
#include <scene/3d/PhComponent3d.hpp>

#include <memory>
#include <string>

// Moves its node to where TF says a frame is: a robot's base_link in the map,
// an arm's tool in its base, a tracked object in the world. The node's local
// transform becomes the frame's pose relative to the reference frame, kept up
// to date as /tf moves it -- in the editor too, as the 3D Sensor component
// shows live points.
//
// So the node's parent stands for the reference frame (the scene root for
// "map", say), and what sits under the node rides with the frame: a ROS
// Device whose device frame is the same base_link, its sensors' points, a
// model of the robot.
//
// ROS's frames are right handed with x forward, y left, z up; a scene is left
// handed with x right, y up, z forward. A frame's forward becomes the node's
// +z (where a camera node looks), its up the node's +y.
class PhRosTfComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRosTfComponent3d();
  ~PhRosTfComponent3d() override;

  // The frame the node follows ("base_link").
  const std::string &getFrame() const;
  void setFrame(const std::string &frame);
  // What its pose is relative to ("map", "odom", "world").
  const std::string &getReferenceFrame() const;
  void setReferenceFrame(const std::string &frame);
  // The frames TF has named, "frame\tframe" per line (options_method).
  std::string getFrameListStr() const;
  std::string getReferenceFrameListStr() const;

  // Whether it is following, or why not.
  PhDiagnostic getStatus() const;

  // A pose in ROS's frames as a scene's local transform: the same motion,
  // seen through the change of axes (and of handedness) between the two.
  static PhMatrix4f rosToScene(const PhMatrix4f &rosPose);

  bool hasLiveContent() const override;

protected:
  void onUpdateContent() override;
};
