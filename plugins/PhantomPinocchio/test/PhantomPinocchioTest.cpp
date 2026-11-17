#include <PhEngine.hpp>
#include <kinematics/PhKinematicsProvider.hpp>
#include "PhPinocchioKinematics.hpp"
#include "PhTestProviders.hpp"

#include <numbers>
#include <random>

#include <Eigen/Geometry>
#include <gtest/gtest.h>

namespace {

using T = PhKinematicJointType;
constexpr double kPi = std::numbers::pi;

PhKinematicJoint link(const std::string &name, int parent,
                      const PhVector3d &offset, T type = T::Fixed,
                      const PhVector3d &axis = PhVector3d::UnitZ()) {
  PhKinematicJoint joint;
  joint.name = name;
  joint.link = name;
  joint.parent = parent;
  joint.origin.position = offset;
  joint.type = type;
  joint.axis = axis;
  return joint;
}

// A six-axis arm: yaw, two pitches, roll, pitch, roll.
PhKinematicModel sixAxis() {
  PhKinematicModel model;
  model.joints.push_back(link("base", -1, PhVector3d::Zero()));
  model.joints.push_back(
      link("j1", 0, PhVector3d::Zero(), T::Revolute, PhVector3d::UnitY()));
  model.joints.push_back(link("j2", 1, PhVector3d(0, 0.1, 0), T::Revolute));
  model.joints.push_back(link("j3", 2, PhVector3d(0.3, 0, 0), T::Revolute));
  model.joints.push_back(
      link("j4", 3, PhVector3d(0.25, 0, 0), T::Revolute, PhVector3d::UnitX()));
  model.joints.push_back(link("j5", 4, PhVector3d(0.05, 0, 0), T::Revolute));
  model.joints.push_back(
      link("j6", 5, PhVector3d(0.05, 0, 0), T::Revolute, PhVector3d::UnitX()));
  model.joints.push_back(link("tool", 6, PhVector3d(0.05, 0, 0)));
  // Turned origins and an anchor off the joint's origin, which Pinocchio
  // must carry the same way.
  model.joints[3].origin.rotation = PhQuaterniond(
      Eigen::Quaterniond(Eigen::AngleAxisd(0.3, Eigen::Vector3d::UnitX())));
  model.joints[5].anchor = PhVector3d(0.01, 0.02, 0);
  return model;
}

// Shoulder and elbow as balls, a slide at the base.
PhKinematicModel ballArm() {
  PhKinematicModel model;
  model.joints.push_back(link("base", -1, PhVector3d::Zero()));
  model.joints.push_back(
      link("lift", 0, PhVector3d::Zero(), T::Prismatic, PhVector3d::UnitY()));
  model.joints.push_back(link("shoulder", 1, PhVector3d(0, 0.2, 0), T::Ball));
  model.joints.push_back(link("elbow", 2, PhVector3d(0.3, 0, 0), T::Ball));
  model.joints.push_back(link("hand", 3, PhVector3d(0.25, 0, 0)));
  model.joints[1].lower = -0.2;
  model.joints[1].upper = 0.2;
  model.joints[3].upper = 2.0;
  model.joints[3].twist = 0.4;
  model.joints[3].axis = PhVector3d::UnitX();
  return model;
}

double angleBetween(const PhQuaterniond &a, const PhQuaterniond &b) {
  const double angle = (a.inverse() * b).normalized().angle();
  return std::min(angle, 2 * kPi - angle);
}

// Poses reached by both solvers, checked where the engine's model puts them.
void solvesWhatTheEngineSolves(const PhKinematicModel &model, int tip,
                               double spread, bool turn) {
  auto pinocchio = phCreatePinocchioKinematicsProvider()->createSolver(model);
  auto dls = phCreateDlsKinematicsProvider()->createSolver(model);
  ASSERT_TRUE(pinocchio && dls);
  std::mt19937 random(5);
  std::uniform_real_distribution<double> range(-spread, spread);
  for (int trial = 0; trial < 12; ++trial) {
    std::vector<double> pose(static_cast<size_t>(model.coordinateCount()));
    for (double &q : pose)
      q = range(random);
    // A pose within the limits, so that it can be reached.
    for (size_t j = 0, k = 0; j < model.joints.size(); ++j) {
      const int dof = model.joints[j].dof();
      if (dof > 0)
        model.joints[j].clamp(std::span<double>(pose.data() + k, dof));
      k += static_cast<size_t>(dof);
    }
    const PhKinematicPose goal = model.forward(pose)[static_cast<size_t>(tip)];
    PhIkRequest request;
    request.targets.push_back(
        {tip, goal.position, goal.rotation, 1.0, turn ? 1.0 : 0.0});
    for (auto *solver : {pinocchio.get(), dls.get()}) {
      const PhIkResult result = solver->solve(request);
      ASSERT_TRUE(result.reached)
          << (solver == pinocchio.get() ? "pinocchio" : "dls") << " trial "
          << trial;
      const PhKinematicPose got =
          model.forward(result.coordinates)[static_cast<size_t>(tip)];
      EXPECT_LT((got.position - goal.position).norm(), 2e-4);
      if (turn)
        EXPECT_LT(angleBetween(got.rotation, goal.rotation), 2e-3);
    }
  }
}

} // namespace

TEST(PhantomPinocchio, ReachesWhatTheEnginesSolverReaches) {
  solvesWhatTheEngineSolves(sixAxis(), 7, 1.2, true);
}

TEST(PhantomPinocchio, BallsSlidesAndTheirLimits) {
  solvesWhatTheEngineSolves(ballArm(), 4, 0.9, false);
  // Out of reach: as near as it gets, within the limits.
  const PhKinematicModel model = ballArm();
  auto solver = phCreatePinocchioKinematicsProvider()->createSolver(model);
  PhIkRequest request;
  request.targets.push_back({4, PhVector3d(0, 3.0, 0)});
  const PhIkResult result = solver->solve(request);
  EXPECT_FALSE(result.reached);
  EXPECT_LE(result.coordinates[0], 0.2 + 1e-12);
  const PhKinematicPose got = model.forward(result.coordinates)[4];
  EXPECT_NEAR((got.position - PhVector3d(0, 3.0, 0)).norm(),
              3.0 - (0.2 + 0.2 + 0.55), 1e-3);
}

// Registered with the server, it is chosen by name; unregistered (the plugin
// unloading), a solver it handed out is destroyed and answers with the seed.
TEST(PhantomPinocchio, ItsSolversGoWithIt) {
  PhTestProviders providers;
  providers.add(phCreateDlsKinematicsProvider());
  providers.add(phCreatePinocchioKinematicsProvider());
  const auto names = PhTestProviders::server().getNames(
      std::string(PhKinematicsProvider::kKind));
  ASSERT_EQ(names.size(), 2u);
  EXPECT_EQ(names[1], "pinocchio");
  const PhKinematicModel model = sixAxis();
  auto solver = phCreateKinematicsSolver(model, "pinocchio");
  ASSERT_TRUE(solver);
  PhIkRequest request;
  request.targets.push_back(
      {7, model.forward({0.2, 0.3, -0.4, 0, 0.5, 0})[7].position});
  EXPECT_TRUE(solver->solve(request).reached);

  providers.remove<PhKinematicsProvider>("pinocchio");
  request.seed = {0.1, 0.2};
  const PhIkResult gone = solver->solve(request);
  EXPECT_FALSE(gone.reached);
  ASSERT_EQ(gone.coordinates.size(), 6u);
  EXPECT_DOUBLE_EQ(gone.coordinates[0], 0.1);
  EXPECT_DOUBLE_EQ(gone.coordinates[5], 0.0);
}
