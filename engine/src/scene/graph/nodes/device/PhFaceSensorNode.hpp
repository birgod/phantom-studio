#pragma once

#include "device/sensor/PhFaces.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/nodes/device/PhSensorNode.hpp"

#include <memory>

// What a Face Tracker sees. `faces` is a tensor with one row for each face:
// id, x, y, width, height (pixels), score, known (1 when it is someone the
// tracker knows), yaw, pitch, roll (degrees, as the camera sees the head:
// turned to the picture's right, up, its top to the picture's right), and where
// the head is (x, y, z, metres in a scene's axes from the camera). `person` is
// who the largest face is; `appeared` / `disappeared` go off as faces come and
// go, and `recognized` when a face is found to be someone, with the face's id
// in `id` and who in `name`, once for each.
class PH_API PhFaceSensorNode : public PhSensorNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhFaceSensorNode();
  ~PhFaceSensorNode() override;

  void process() override;
};

// Yaw, pitch and roll in degrees of a head in the optical frame, as the Face
// Sensor and Detect Faces nodes give them.
PH_API PhVector3f phHeadAngles(const PhQuaternionf &optical);
