#pragma once

#include "reflection/PhApi.hpp"

#include <span>
#include <vector>

#include <Eigen/Geometry>

// Bones that hang on a figure and swing -- hair, a tail, a skirt -- knowing no
// node. In the world, in metres.

// What keeps a bone's end out of it.
struct PH_API PhSwingShape {
  enum class Kind {
    Plane,     // solid below its own y = 0
    Box,       // `size` is half of each side
    Cylinder,  // x: the radius; y: half the height
    Ellipsoid, // half of each axis
    Capsule,   // x: the radius; y: half the way between the ends' middles
  };
  Kind kind = Kind::Capsule;
  Eigen::Vector3f size{0.5f, 0.5f, 0.5f};
  Eigen::Isometry3f place = Eigen::Isometry3f::Identity();

  // How far outside of it a place is, less than 0 inside, and which way is out.
  float away(const Eigen::Vector3f &at, Eigen::Vector3f &out) const;
};

struct PH_API PhSwingSettings {
  float stiffness = 2.0f;  // how often it would swing to and fro, a second
  float damping = 0.3f;    // 1: back to rest without swinging past it
  float mostAngle = 90.0f; // degrees from how it rests, to all sides
  float radius = 0.02f;    // of the bone, to what it hits
};

// The end of a bone, and how fast it is.
struct PhSwingEnd {
  Eigen::Vector3f at = Eigen::Vector3f::Zero();
  Eigen::Vector3f speed = Eigen::Vector3f::Zero();
};

// What of a shape a bone may be in: where it is so at rest, it was made so.
struct PhSwingTouch {
  const PhSwingShape *shape = nullptr;
  float allowed = 0.0f; // 0 or less
};

// Takes the end of a bone that is held at `head` on by `seconds`: back to where
// it rests -- `rests`, which way, and `length` -- and where `pull`, an
// acceleration, takes it. Short steps only (kPhSwingStep).
constexpr float kPhSwingStep = 1.0f / 120.0f;
PH_API void phSwing(PhSwingEnd &end, const Eigen::Vector3f &head,
                    const Eigen::Vector3f &rests, float length,
                    const PhSwingSettings &settings,
                    const Eigen::Vector3f &pull,
                    std::span<const PhSwingTouch> touches, float seconds);
