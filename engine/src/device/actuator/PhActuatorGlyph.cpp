#include "device/actuator/PhActuatorGlyph.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace {

using Glyph = PhActuatorGlyph;
using Role = PhActuatorGlyph::Role;

constexpr float kPi = std::numbers::pi_v<float>;
constexpr int kArcSegments = 32;
// How far round a full-scale speed or effort sweeps: most of a turn, so the
// sign of a small one still reads from its direction.
constexpr float kFullSweep = 1.5f * kPi;

// On the actuator's xy plane, `angle` from +x towards +y.
PhVector3f onCircle(float angle, float radius) {
  return PhVector3f(std::cos(angle) * radius, std::sin(angle) * radius, 0.0f);
}

std::vector<PhVector3f> arc(float from, float to, float radius) {
  std::vector<PhVector3f> points;
  const int segments =
      std::max(2, static_cast<int>(std::ceil(std::abs(to - from) /
                                             (2.0f * kPi) * kArcSegments)));
  for (int i = 0; i <= segments; ++i)
    points.push_back(onCircle(from + (to - from) * i / segments, radius));
  return points;
}

void add(Glyph &glyph, Role role, std::vector<PhVector3f> points,
         bool closed = false) {
  glyph.paths.push_back({role, std::move(points), closed});
}

void mark(Glyph &glyph, Role role, const PhVector3f &position) {
  glyph.markers.push_back({role, position});
}

PhVector3f along(float z) { return PhVector3f(0.0f, 0.0f, z); }

// What a full-scale speed or effort is, for drawing: the range's larger end,
// or a nominal one when there is none.
float fullScale(const PhActuator &actuator, PhActuatorRange range) {
  if (range.isLimited())
    return std::max(std::abs(range.min), std::abs(range.max));
  if (actuator.type() == PhActuatorType::Velocity &&
      actuator.motion() == PhActuatorMotion::Rotary)
    return 2.0f * kPi; // a turn a second
  return 1.0f;         // a metre a second, a newton(-metre)
}

void position(Glyph &glyph, const PhActuator &actuator, PhActuatorRange range,
              float size) {
  if (actuator.motion() == PhActuatorMotion::Rotary) {
    if (range.isLimited())
      add(glyph, Role::Travel, arc(range.min, range.max, size));
    else
      add(glyph, Role::Travel, arc(0.0f, 2.0f * kPi, size), true);
    if (actuator.hasTarget()) {
      const PhVector3f tip = onCircle(actuator.target(), size * 1.15f);
      add(glyph, Role::Target, {PhVector3f(0, 0, 0), tip});
      mark(glyph, Role::Target, tip);
    }
    if (actuator.hasFeedback()) {
      const PhVector3f tip = onCircle(actuator.feedback(), size * 0.9f);
      add(glyph, Role::Feedback, {PhVector3f(0, 0, 0), tip});
      mark(glyph, Role::Feedback, tip);
    }
    return;
  }
  // Linear: the stroke along +z, in metres as they are.
  add(glyph, Role::Travel,
      range.isLimited() ? std::vector{along(range.min), along(range.max)}
                        : std::vector{along(0.0f), along(size)});
  const float tick = size * 0.15f;
  if (actuator.hasTarget()) {
    const float z = actuator.target();
    add(glyph, Role::Target,
        {PhVector3f(-tick, 0.0f, z), PhVector3f(tick, 0.0f, z)});
    mark(glyph, Role::Target, along(z));
  }
  if (actuator.hasFeedback())
    mark(glyph, Role::Feedback, along(actuator.feedback()));
}

void rate(Glyph &glyph, const PhActuator &actuator, PhActuatorRange range,
          float size) {
  const float scale = fullScale(actuator, range);
  const auto fraction = [scale](float value) {
    return std::clamp(value / scale, -1.0f, 1.0f);
  };
  if (actuator.motion() == PhActuatorMotion::Rotary) {
    add(glyph, Role::Travel, arc(0.0f, 2.0f * kPi, size * 0.8f), true);
    if (actuator.hasTarget()) {
      const float sweep = fraction(actuator.target()) * kFullSweep;
      add(glyph, Role::Target, arc(0.0f, sweep, size));
      mark(glyph, Role::Target, onCircle(sweep, size));
    }
    if (actuator.hasFeedback()) {
      const float sweep = fraction(actuator.feedback()) * kFullSweep;
      add(glyph, Role::Feedback, arc(0.0f, sweep, size * 0.6f));
      mark(glyph, Role::Feedback, onCircle(sweep, size * 0.6f));
    }
    return;
  }
  add(glyph, Role::Travel, {along(-size), along(size)});
  if (actuator.hasTarget()) {
    const float z = fraction(actuator.target()) * size;
    add(glyph, Role::Target, {along(0.0f), along(z)});
    mark(glyph, Role::Target, along(z));
  }
  if (actuator.hasFeedback())
    mark(glyph, Role::Feedback, along(fraction(actuator.feedback()) * size));
}

void level(Glyph &glyph, const PhActuator &actuator, float size) {
  const float w = size * 0.12f;
  add(glyph, Role::Travel,
      {PhVector3f(-w, 0, 0), PhVector3f(w, 0, 0), PhVector3f(w, 0, size),
       PhVector3f(-w, 0, size)},
      true);
  if (actuator.hasTarget()) {
    const float z = actuator.target() * size;
    add(glyph, Role::Target, {along(0.0f), along(z)});
    mark(glyph, Role::Target, along(z));
  }
  if (actuator.hasFeedback())
    mark(glyph, Role::Feedback, along(actuator.feedback() * size));
}

std::vector<PhVector3f> square(float half) {
  return {PhVector3f(-half, -half, 0), PhVector3f(half, -half, 0),
          PhVector3f(half, half, 0), PhVector3f(-half, half, 0)};
}

void toggle(Glyph &glyph, const PhActuator &actuator, float size) {
  add(glyph, Role::Travel, square(size * 0.4f), true);
  glyph.on = actuator.hasTarget() && actuator.target() >= 0.5f;
  if (glyph.on)
    add(glyph, Role::Target, square(size * 0.25f), true);
  if (actuator.hasFeedback() && actuator.feedback() >= 0.5f)
    mark(glyph, Role::Feedback, PhVector3f(0, 0, 0));
}

} // namespace

PhActuatorGlyph phActuatorGlyph(const PhActuator &actuator, float size) {
  PhActuatorGlyph glyph;
  const PhActuatorRange range = actuator.range();
  switch (actuator.type()) {
  case PhActuatorType::Position:
    position(glyph, actuator, range, size);
    break;
  case PhActuatorType::Velocity:
  case PhActuatorType::Effort:
    rate(glyph, actuator, range, size);
    break;
  case PhActuatorType::Level:
    level(glyph, actuator, size);
    break;
  case PhActuatorType::Switch:
    toggle(glyph, actuator, size);
    break;
  }
  return glyph;
}
