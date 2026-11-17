#pragma once

#include "core/PhProvider.hpp"
#include "kinematics/PhKinematicModel.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

// Where a link is to be: a frame in the model's, and how much each half of it
// matters. A rotation weight of 0 asks only where the link is, not how it is
// turned -- what an arm with fewer than six joints can mostly answer.
struct PH_API PhIkTarget {
  int link = -1; // index in PhKinematicModel::joints
  PhVector3d position = PhVector3d::Zero();
  PhQuaterniond rotation = PhQuaterniond::Identity();
  double positionWeight = 1.0;
  double rotationWeight = 0.0;
};

struct PH_API PhIkRequest {
  std::vector<PhIkTarget> targets;
  // Where to start, a coordinate vector: where the robot is now, so the answer
  // is the nearest one and not a leap to another. Empty starts at zero.
  std::vector<double> seed;
  int maxIterations = 100;
  // Close enough: metres, and radians for a target that asks for a rotation.
  double positionTolerance = 1e-4;
  double rotationTolerance = 1e-3;
  // Further starts tried, spread over the joints' ranges, when the seed's does
  // not get there. Its answer is kept whenever it does.
  int restarts = 4;
};

struct PH_API PhIkResult {
  // The coordinate vector found: within every joint's limits, and the nearest
  // the solver got when the targets cannot all be reached.
  std::vector<double> coordinates;
  bool reached = false;
  // The worst over the targets: metres, and radians among those asking for a
  // rotation.
  double positionError = 0.0;
  double rotationError = 0.0;
  int iterations = 0;
};

// A solver made for one model, which may prepare whatever it needs from it once
// (a provider library's own model). One thread at a time.
class PH_API PhKinematicsSolver {
public:
  virtual ~PhKinematicsSolver() = default;

  virtual PhIkResult solve(const PhIkRequest &request) = 0;
};

// A way of solving kinematics, registered by name (PhProviderServer): the
// engine's own, or a plugin's (Pinocchio, IKFast). Core carries no library
// dependency. The solvers made through phCreateKinematicsSolver go with their
// provider; any it made otherwise must be gone before its plugin is unmapped:
// they are its code.
class PH_API PhKinematicsProvider : public PhProvider {
public:
  static constexpr std::string_view kKind = "kinematics";
  virtual ~PhKinematicsProvider() = default;

  virtual std::string displayName() const { return name(); }

  // Null when this provider cannot solve the model.
  virtual std::unique_ptr<PhKinematicsSolver>
  createSolver(const PhKinematicModel &model) = 0;
};

// The engine's own way ("dls", damped least squares), registered by the
// engine as the kinematics default.
PH_API std::shared_ptr<PhKinematicsProvider> phCreateDlsKinematicsProvider();

// A solver for `model` from the provider of this name, or from the default
// (the engine's own) when the name is empty (PhProviderServer). Null when there
// is no such provider or it cannot solve the model; with no engine at all, the
// engine's own. Held as long as the caller
// likes: when its provider goes (its plugin unloading) the solver inside is
// destroyed, and this answers with the seed, unreached.
PH_API std::unique_ptr<PhKinematicsSolver>
phCreateKinematicsSolver(const PhKinematicModel &model,
                         const std::string &provider = {});
