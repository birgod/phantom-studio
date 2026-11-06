#pragma once

#include "PhApi.hpp"
#include "PhPointCloud.hpp"
#include "PhSensors.hpp"
#include "PhVector.hpp"
#include <cstdint>
#include <memory>
#include <vector>

// Things being followed across a plane, each keeping its id for as long as it
// is followed: people on a floor, hands on a wall, things on a table. Positions
// are metres on the plane in scene axes (x right, z forward, y = 0), so a
// Sensor component shows them where a node at that place would be.

// What something is doing, as a content wants to know it. Stored by name.
enum class PhObjectMotion : uint8_t {
  Moving,
  Settling, // has just stopped moving, and may yet go on
  Stopped,
};

struct PhTrackedObject {
  int id = 0;
  PhVector3f position = PhVector3f(0.0f, 0.0f, 0.0f);
  PhVector3f velocity = PhVector3f(0.0f, 0.0f, 0.0f); // metres a second
  float width = 0.0f;                                 // across x
  float depth = 0.0f;                                 // across z
  // From the plane to its top, seen from above; 0 when that is not known (a
  // scan across the plane).
  float height = 0.0f;
  PhObjectMotion motion = PhObjectMotion::Moving;
  // False for as long as it is only where it was expected to be: hidden behind
  // something, or just gone.
  bool seen = true;
  float age = 0.0f; // seconds since it was first seen
};

struct PhObjectFrame {
  static constexpr const char *kKind = "Objects";
  PhSensorStamp stamp;
  std::vector<PhTrackedObject> objects;
};

// The objects, as points in the sensor's frame.
PH_API std::shared_ptr<PhPointCloud>
phSensorPoints(const PhObjectFrame &frame, const PhSensorViewParams &params);

using PhObjectSensor = PhSensorOf<PhObjectFrame>;
