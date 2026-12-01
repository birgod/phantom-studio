#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

// Where on a level surface a pixel of a camera's picture is: its ray, through
// the lens, from where the camera is to where it meets the plane y = `height`.
// What a camera on a robot's wrist needs to reach for a thing on the table it
// sees -- the table's height known, nothing else.
//
// `frame` is the Camera Sensor's: its intrinsics, at the picture's size, say
// how pixels map to rays. `pixel` is in that picture (Find Blobs' centre).
// `position` / `rotation` are the camera node's (it looks down its +z), in
// any frame whose y is up: Forward Kinematics with the camera node as its tip
// gives them in the robot's. The answer `point` is in that same frame.
// `hit` is false when the ray runs level or away from the plane.
class PH_API PhPixelToPlaneNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPixelToPlaneNode();
  ~PhPixelToPlaneNode() override;

  float getHeight() const;
  void setHeight(float metres);

  void process() override;
};
