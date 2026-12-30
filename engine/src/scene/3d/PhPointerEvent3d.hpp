#pragma once

#include "core/PhRef.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <optional>

class PhNode3d;

// Where a ray meets what a component draws.
struct PhTouch3d {
  // How far along the ray, in the length of its direction; below 0 for a miss.
  float t = -1.0f;
  // The way the surface faces there, in the world.
  PhVector3f normal = PhVector3f::UnitY();
  PhVector2f uv = PhVector2f::Zero();
  // Which of its copies, of what draws many; -1 for what is one thing.
  int copy = -1;
};

// A point of a camera's picture as a line into the world: from where the
// camera begins to draw, as far as it draws.
struct PhPictureRay3d {
  PhVector3f origin = PhVector3f::Zero();
  PhVector3f direction = PhVector3f::UnitZ(); // of length 1
  float length = 0.0f;
  // The way the camera looks: what is as far as something else lies in a plane
  // across it.
  PhVector3f forward = PhVector3f::UnitZ();
  // It goes through what the camera does not show
  // (PhCameraComponent3d::cullingMask).
  uint32_t layers = 0xffffffffu;
  // Where the camera is, which some things show to at some distances only
  // (PhVisibleRangeComponent3d).
  std::optional<PhVector3f> eye;
};

// A pointer on a 3D scene: a mouse or a finger on the picture of a camera,
// taken to what it is over there.
struct PH_API PhPointerEvent3d {
  // Where it is on what is under it, while that is the node told or something
  // below that one; off it, where the point pressed has been carried to.
  PhVector3f position{0.0f, 0.0f, 0.0f};
  bool onSurface = false;
  PhVector3f normal{0.0f, 1.0f, 0.0f};
  PhVector2f uv{0.0f, 0.0f};
  int copy = -1;
  // The point that was pressed, carried along under the pointer as far from
  // the camera as it was; the same as `position` while nothing is pressed.
  PhVector3f grabbed{0.0f, 0.0f, 0.0f};
  PhVector3f pressedAt{0.0f, 0.0f, 0.0f};
  // The line from the camera through the pointer, and the way the camera
  // looks.
  PhVector3f rayOrigin{0.0f, 0.0f, 0.0f};
  PhVector3f rayDirection{0.0f, 0.0f, 1.0f};
  PhVector3f forward{0.0f, 0.0f, 1.0f};
  int button = 0; // 0 left, 1 middle, 2 right
  int pointer = 0;
  PhVector2f scroll{0.0f, 0.0f}; // notches; +y away from the user
  // The node itself that was hit, or pressed: the one told or one below it.
  PhRef<PhNode3d> part;

  PhNode3d *hitNode() const;
};
