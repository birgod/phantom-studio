#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <deque>
#include <map>
#include <string>
#include <utility>
#include <vector>

// A legged robot's walking policy, as a trainer exports it: what it reads and
// what its outputs mean, so a runtime feeds it exactly as it was trained.
//
// The contract travels in the model's metadata (an ONNX model's custom
// properties), written by the exporter:
//   policy_io_yaml    the trainer's I/O file: the observation terms in order
//                     (name, size, scale), their history, the action's scale
//                     and clip, the control period, the command ranges;
//   joint_names       the actuators the action drives, in order, comma
//                     separated;
//   default_pose_rad  the pose an action of zero holds, in the same order.
//
// The observation is the terms concatenated, each with `history` samples,
// oldest first, flattened term by term (as Isaac Lab's observation groups):
// [t0(k-2), t0(k-1), t0(k), t1(k-2), ...]. After a reset the history is filled
// with the first sample. A term's value is multiplied by its scale.
//
// The terms a runtime knows:
//   base_ang_vel       the body's angular velocity, rad/s, body frame (3)
//   projected_gravity  the unit gravity vector in the body frame (3)
//   velocity_command   vx, vy (m/s), yaw rate (rad/s), body yaw frame (3)
//   joint_pos_rel      joint position minus the default pose (per joint)
//   joint_vel          joint velocity, rad/s (per joint)
//   last_action        the previous raw action (per joint)
struct PhPolicyTerm {
  std::string name;
  int size = 0;
  float scale = 1.0f;
};

struct PH_API PhPolicySpec {
  std::vector<std::string> joints;
  std::vector<float> defaultPose;
  std::vector<PhPolicyTerm> terms;
  int history = 1;
  float actionScale = 1.0f;
  float actionClip = 0.0f; // |action| bound before scaling; 0: none
  double period = 0.02;    // seconds a step
  double gaitPeriod =
      0.0; // gait clock cycle in seconds (gait.period_s); 0: none
  // Command ranges, [min, max] each: vx, vy, yaw rate.
  std::pair<float, float> commandX{0.0f, 0.0f};
  std::pair<float, float> commandY{0.0f, 0.0f};
  std::pair<float, float> commandYaw{0.0f, 0.0f};

  int observationSize() const;
};

// The spec from a model's metadata. False with the reason in `error` when it
// is missing or does not add up (a term it does not know, a size off).
PH_API bool phReadPolicySpec(const std::map<std::string, std::string> &meta,
                             PhPolicySpec &spec, std::string &error);

// Builds the observation step by step, with the history the policy expects.
class PH_API PhPolicyObservation {
public:
  explicit PhPolicyObservation(PhPolicySpec spec);

  void reset();
  // One step's values by term name, unscaled. False (with why) when a term is
  // missing or the wrong size.
  bool build(const std::map<std::string, std::vector<float>> &values,
             std::vector<float> &observation, std::string &error);

private:
  PhPolicySpec _spec;
  std::map<std::string, std::deque<std::vector<float>>> _history;
};

// The action the robot acts on: the raw action clipped to the contract's
// +-clip, non-finite values as 0. It is also the last_action observation of
// the next step, so a policy cannot feed an ever larger output back to itself.
PH_API std::vector<float> phPolicyClipAction(const PhPolicySpec &spec,
                                             const std::vector<float> &action);

// The gait_phase observation after `steps` policy steps since activation:
// [sin(2 pi phi), cos(2 pi phi)], phi = (steps * period / gaitPeriod) mod 1.
PH_API std::vector<float> phPolicyGaitPhase(const PhPolicySpec &spec,
                                            uint64_t steps);

// Joint targets for a raw action: default pose + scale * clip(action).
PH_API std::vector<float> phPolicyTargets(const PhPolicySpec &spec,
                                          const std::vector<float> &action);

// Where gravity points in the body frame, from an IMU on the body: the gyro
// turns the estimate, the accelerometer pulls it back while it reads about
// one g (a body shaking or falling does not).
class PH_API PhGravityEstimate {
public:
  // gyro in rad/s, accel in m/s^2 (at rest it reads +9.81 up), both in the
  // body frame.
  void update(const PhVector3f &gyro, const PhVector3f &accel, float dt);
  bool valid() const { return _valid; }
  // Unit vector; (0, 0, -1) upright.
  PhVector3f projected() const { return _gravity; }

private:
  PhVector3f _gravity = PhVector3f(0.0f, 0.0f, -1.0f);
  bool _valid = false;
};
