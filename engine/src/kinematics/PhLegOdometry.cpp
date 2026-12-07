#include "kinematics/PhLegOdometry.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

void PhLegOdometry::reset() {
  _gravity = PhGravityEstimate();
  _yaw = 0.0;
  _position = PhVector3d::Zero();
  _lastFeet.clear();
  _lastTurns.clear();
  _lastStanding.clear();
  _stance = 0;
  _travelled = 0.0;
  _lastStep = PhVector3d::Zero();
  _carried = 0;
}

// The body turned level: the least turn that brings its gravity straight down.
PhQuaterniond PhLegOdometry::tilt() const {
  const PhVector3f g = _gravity.projected();
  return PhQuaterniond::fromTwoVectors(PhVector3d(g.x(), g.y(), g.z()),
                                       PhVector3d(0.0, 0.0, -1.0));
}

PhQuaterniond PhLegOdometry::rotation() const {
  return PhQuaterniond(PhVector3d(0.0, 0.0, 1.0), _yaw) * tilt();
}

void PhLegOdometry::addImu(const PhVector3d &gyro, const PhVector3d &accel,
                           double dt) {
  if (dt <= 0.0)
    return;
  const bool wasValid = _gravity.valid();
  _gravity.update(
      PhVector3f(float(gyro.x()), float(gyro.y()), float(gyro.z())),
      PhVector3f(float(accel.x()), float(accel.y()), float(accel.z())),
      float(dt));
  if (wasValid) // the turn about the world's up, from the level frame
    _yaw += (tilt() * gyro).z() * dt;
}

void PhLegOdometry::addFeet(const std::vector<PhVector3d> &feet, double dt,
                            const std::vector<PhQuaterniond> &turns) {
  if (!valid() || feet.empty())
    return;
  const PhQuaterniond turn = rotation();
  std::vector<PhVector3d> world;
  world.reserve(feet.size());
  double lowest = std::numeric_limits<double>::infinity();
  for (const PhVector3d &foot : feet) {
    world.push_back(turn * foot);
    lowest = std::min(lowest, world.back().z());
  }
  std::vector<PhQuaterniond> worldTurns;
  if (turns.size() == feet.size())
    for (const PhQuaterniond &foot : turns)
      worldTurns.push_back(turn * foot);
  std::vector<bool> standing(feet.size());
  for (size_t i = 0; i < feet.size(); ++i)
    standing[i] = world[i].z() <= lowest + contactBand;

  if (_lastFeet.size() == feet.size()) {
    // The feet that stood at both updates, moving together: the most of them
    // that move with one foot (the lower group when as many move with
    // another), less those that move on -- swinging past the ground.
    const double slip =
        dt > 0.0 ? slipSpeed * dt : std::numeric_limits<double>::infinity();
    // How each foot moved against the body, less what rolling on the ground
    // moved its centre: the turn's small rotation vector across the radius.
    const bool rolls = footRadius > 0.0 && !worldTurns.empty() &&
                       _lastTurns.size() == worldTurns.size();
    std::vector<PhVector3d> motion(feet.size());
    for (size_t i = 0; i < feet.size(); ++i) {
      motion[i] = world[i] - _lastFeet[i];
      if (rolls) {
        PhQuaterniond delta = worldTurns[i] * _lastTurns[i].inverse();
        if (delta.w() < 0.0)
          delta = PhQuaterniond(-delta.w(), -delta.x(), -delta.y(), -delta.z());
        const PhVector3d spin =
            PhVector3d(delta.x(), delta.y(), delta.z()) * 2.0;
        motion[i] -= spin.cross(PhVector3d(0.0, 0.0, footRadius));
      }
    }
    const auto together = [&](size_t i, size_t j) {
      return PhVector3d(motion[i] - motion[j]).norm() <= slip;
    };
    int reference = -1, best = 0;
    double bestHeight = 0.0;
    for (size_t i = 0; i < feet.size(); ++i) {
      if (!standing[i] || !_lastStanding[i])
        continue;
      int with = 0;
      double height = 0.0;
      for (size_t j = 0; j < feet.size(); ++j)
        if (standing[j] && _lastStanding[j] && together(i, j)) {
          ++with;
          height += world[j].z();
        }
      height /= with;
      if (with > best || (with == best && height < bestHeight)) {
        reference = int(i);
        best = with;
        bestHeight = height;
      }
    }
    PhVector3d moved = PhVector3d::Zero();
    int counted = 0;
    for (size_t i = 0; reference >= 0 && i < feet.size(); ++i) {
      if (!standing[i] || !_lastStanding[i])
        continue; // in the air, or just put down: counted from the next
      if (!together(i, size_t(reference))) {
        standing[i] = false; // swinging past the ground
        continue;
      }
      moved += motion[i];
      ++counted;
    }
    // A trot hands the weight from one pair to the other in one update: no
    // foot stood at both, so that update takes the step before it, once.
    PhVector3d step = PhVector3d::Zero();
    if (counted > 0)
      step = -moved / double(counted);
    else if (_carried == 0)
      step = _lastStep;
    _carried = counted > 0 ? 0 : _carried + 1;
    _lastStep = step;
    _position += step;
    _travelled += step.norm();
  }
  _stance = 0;
  for (const bool on : standing)
    _stance += on ? 1 : 0;
  _lastFeet = std::move(world);
  _lastTurns = std::move(worldTurns);
  _lastStanding = std::move(standing);
}
