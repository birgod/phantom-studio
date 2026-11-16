#pragma once

#include "device/actuator/PhActuator.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <vector>

// How an actuator is drawn in the 3D view, as plain geometry in its own frame
// (PhActuator::toDevice, the optical convention). Worked out here rather than
// in the component so what a servo at +90 degrees looks like is a fact a test
// can check, not a picture someone has to look at.
//
// Three things, each its own colour when drawn:
//   Travel    where it can go: a servo's arc, a slide's stroke, a dimmer's bar
//   Target    what it was told: the needle, the filled part, the arc swept
//   Feedback  what it measured, when it can
struct PhActuatorGlyph {
  enum class Role : uint8_t { Travel, Target, Feedback };

  struct Path {
    Role role = Role::Travel;
    std::vector<PhVector3f> points;
    bool closed = false;
  };
  struct Marker {
    Role role = Role::Target;
    PhVector3f position = PhVector3f(0.0f, 0.0f, 0.0f);
  };

  std::vector<Path> paths;
  std::vector<Marker> markers;
  // A switch that is on: drawn filled.
  bool on = false;
};

// `size` is the glyph's radius in metres: a servo's arc, a bar's length.
PH_API PhActuatorGlyph phActuatorGlyph(const PhActuator &actuator, float size);
