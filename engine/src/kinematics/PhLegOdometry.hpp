#pragma once

#include "device/sensor/PhGravityEstimate.hpp"
#include "math/PhQuaternion.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <vector>

// Where a walking robot's body has gone, from its legs and its IMU: the feet
// that stand on the ground do not move, so the body moves the other way to
// how they move under it.
//
// In a ROS frame (x forward, y left, z up), the world's z up and its x the
// way the body faced when it started:
//   attitude  roll and pitch from the IMU's gravity (PhGravityEstimate, the
//             accelerometer trusted near one g), yaw from its gyro turned into
//             the level frame: no compass, so the heading drifts as the gyro
//             does.
//   position  each update's feet, in the body frame (forward kinematics of
//             the joints the robot reports), turned by the attitude: a foot
//             counts as standing when it is within `contactBand` of the
//             lowest and moves with the others that stand (slower than
//             `slipSpeed` against them; of two groups, the more feet, then
//             the lower): a swinging foot passes close to the ground at
//             lift-off and touch-down, but moves on. The body moves
//             by minus the mean motion of the feet that stood both now and at
//             the update before (an update where none did, as a trot changes
//             pairs, repeats the step before it, once). A round foot rolls
//             as it turns (`footRadius`). A body carried
//             with its feet off the ground, or sliding feet, is not seen.
//
// Plain values: fed from any thread (one at a time), no scene, no device.
class PH_API PhLegOdometry {
public:
  void reset();

  // An IMU sample in the body's axes: rad/s, and specific force in m/s^2
  // (+9.81 up at rest); dt since the previous one.
  void addImu(const PhVector3d &gyro, const PhVector3d &accel, double dt);

  // Where each foot is in the body frame now, dt since the last update; the
  // same feet in the same order at every update. With how each is turned in
  // the body frame too, a round foot of `footRadius` rolls: its centre moves
  // over the ground as it turns.
  void addFeet(const std::vector<PhVector3d> &feet, double dt,
               const std::vector<PhQuaterniond> &turns = {});

  // Whether the IMU has set the attitude yet: before, nothing moves.
  bool valid() const { return _gravity.valid(); }
  // The body in the world: where it is and how it is turned.
  PhVector3d position() const { return _position; }
  PhQuaterniond rotation() const;
  double yaw() const { return _yaw; }
  // The feet counted as standing at the last update.
  int stance() const { return _stance; }
  // Distance moved, summed over updates (what the body walked).
  double travelled() const { return _travelled; }

  // How far above the lowest foot another still counts as standing, m.
  double contactBand = 0.015;
  // How fast a foot may move against the lowest standing one and still
  // count as standing, m/s.
  double slipSpeed = 0.1;
  // The radius of a round foot, m, whose centre `feet` gives: it rolls on the
  // ground. 0: a point.
  double footRadius = 0.0;

private:
  PhQuaterniond tilt() const;

  PhGravityEstimate _gravity;
  double _yaw = 0.0;
  PhVector3d _position = PhVector3d::Zero();
  std::vector<PhVector3d> _lastFeet;     // in the world's axes, from the body
  std::vector<PhQuaterniond> _lastTurns; // the feet's, in the world's axes
  std::vector<bool> _lastStanding;
  int _stance = 0;
  double _travelled = 0.0;
  PhVector3d _lastStep = PhVector3d::Zero();
  int _carried = 0; // updates since a foot last stood at both ends
};
