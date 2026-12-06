#include "ml/PhLocomotionPolicy.hpp"

#include "PhEngine.hpp"
#include "core/PhTensor.hpp"
#include "device/actuator/PhActuator.hpp"
#include "device/sensor/PhSensors.hpp"
#include "ml/PhMlBackend.hpp"
#include "resource/ml/PhLocomotionPolicyResource.hpp"
#include "resource/ml/PhModelResource.hpp"
#include "PhTestProviders.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <mutex>
#include <numbers>
#include <thread>

#include <gtest/gtest.h>

namespace {

// policy_io.yaml as the trainer writes it, for a two-joint robot.
constexpr const char *kIoYaml = R"(schema_version: 1
control: {sim_dt_s: 0.005, decimation: 4, episode_length_s: 20.0}
joint_order: leg_major
default_pose: nominal
observations:
  history: 2
  terms:
    - {name: base_ang_vel, size: 3, scale: 0.25, noise: 0.2}
    - {name: projected_gravity, size: 3, scale: 1.0, noise: 0.05}
    - {name: velocity_command, size: 3, scale: 1.0, noise: 0.0}
    - {name: joint_pos_rel, size: 2, scale: 1.0, noise: 0.01}
    - {name: joint_vel, size: 2, scale: 0.05, noise: 1.5}
    - {name: last_action, size: 2, scale: 1.0, noise: 0.0}
action: {size: 2, scale: 0.25, clip: 4.0}
commands:
  lin_vel_x_m_s: [-0.3, 0.5]
  lin_vel_y_m_s: [-0.2, 0.2]
  ang_vel_z_rad_s: [-1.0, 1.0]
)";

std::map<std::string, std::string> contract() {
  return {{"policy_io_yaml", kIoYaml},
          {"joint_names", "hip,knee"},
          {"default_pose_rad", "0.1,-1.0"},
          {"obs_size", "30"}};
}

bool waitFor(const std::function<bool()> &done, double seconds = 5.0) {
  const auto until =
      std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
  while (std::chrono::steady_clock::now() < until) {
    if (done())
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(3));
  }
  return done();
}

} // namespace

TEST(PhLocomotionPolicy, TheContractIsReadFromTheModel) {
  PhPolicySpec spec;
  std::string error;
  ASSERT_TRUE(phReadPolicySpec(contract(), spec, error)) << error;
  EXPECT_EQ(spec.joints, (std::vector<std::string>{"hip", "knee"}));
  EXPECT_EQ(spec.observationSize(), 30);
  EXPECT_DOUBLE_EQ(spec.period, 0.02);
  EXPECT_FLOAT_EQ(spec.commandX.second, 0.5f);

  auto wrong = contract();
  wrong["obs_size"] = "31";
  EXPECT_FALSE(phReadPolicySpec(wrong, spec, error));
  wrong = contract();
  wrong["policy_io_yaml"] = std::string(kIoYaml) + "\n";
  wrong["joint_names"] = "hip";
  wrong["default_pose_rad"] = "0.1";
  EXPECT_FALSE(phReadPolicySpec(wrong, spec, error)) << "per-joint sizes";
  wrong = contract();
  wrong.erase("policy_io_yaml");
  EXPECT_FALSE(phReadPolicySpec(wrong, spec, error));
}

// A stand-up policy observes no command and its contract has no command
// ranges: it reads, and the commands clamp to zero.
TEST(PhLocomotionPolicy, AContractWithoutCommandsReads) {
  std::string yaml = kIoYaml;
  yaml.erase(yaml.find("    - {name: velocity_command"),
             std::string("    - {name: velocity_command, size: 3, scale: 1.0, "
                         "noise: 0.0}\n")
                 .size());
  yaml.erase(yaml.find("commands:"));
  auto standUp = contract();
  standUp["policy_io_yaml"] = yaml;
  standUp["obs_size"] = "24";
  PhPolicySpec spec;
  std::string error;
  ASSERT_TRUE(phReadPolicySpec(standUp, spec, error)) << error;
  EXPECT_EQ(spec.observationSize(), 24);
  EXPECT_FLOAT_EQ(spec.commandX.first, 0.0f);
  EXPECT_FLOAT_EQ(spec.commandX.second, 0.0f);
}

// A clocked policy observes the gait phase: steps since activation times the
// policy period over the gait period, as sin and cos, starting at phase 0.
TEST(PhLocomotionPolicy, TheGaitClockCountsStepsFromActivation) {
  std::string yaml = kIoYaml;
  const std::string last = "    - {name: last_action, size: 2, scale: 1.0, "
                           "noise: 0.0}\n";
  yaml.insert(yaml.find(last) + last.size(),
              "    - {name: gait_phase, size: 2, scale: 1.0, noise: 0.0}\n");
  auto clocked = contract();
  clocked["policy_io_yaml"] = yaml;
  clocked["obs_size"] = "34";
  PhPolicySpec spec;
  std::string error;
  EXPECT_FALSE(phReadPolicySpec(clocked, spec, error)) << "no gait.period_s";
  clocked["policy_io_yaml"] = yaml + "gait: {period_s: 0.6, duty: 0.5}\n";
  ASSERT_TRUE(phReadPolicySpec(clocked, spec, error)) << error;
  EXPECT_DOUBLE_EQ(spec.gaitPeriod, 0.6);
  EXPECT_EQ(spec.observationSize(), 34);

  const auto at = [&](uint64_t steps) {
    return phPolicyGaitPhase(spec, steps);
  };
  EXPECT_NEAR(at(0)[0], 0.0f, 1e-6f);
  EXPECT_NEAR(at(0)[1], 1.0f, 1e-6f);
  EXPECT_NEAR(at(15)[0], 0.0f, 1e-5f) << "half a cycle";
  EXPECT_NEAR(at(15)[1], -1.0f, 1e-5f);
  EXPECT_NEAR(at(30)[1], 1.0f, 1e-5f) << "a whole cycle";
  EXPECT_NEAR(at(3000)[1], 1.0f, 1e-4f) << "100 cycles";
}

// As Isaac Lab lays it out: term by term, oldest first, the first sample
// filling the history.
TEST(PhLocomotionPolicy, TheObservationIsTermMajorOldestFirst) {
  PhPolicySpec spec;
  std::string error;
  ASSERT_TRUE(phReadPolicySpec(contract(), spec, error));
  PhPolicyObservation observation(spec);
  const auto values = [](float k) {
    return std::map<std::string, std::vector<float>>{
        {"base_ang_vel", {k, k, k}},     {"projected_gravity", {0, 0, -1}},
        {"velocity_command", {k, 0, 0}}, {"joint_pos_rel", {k, -k}},
        {"joint_vel", {20 * k, 20 * k}}, {"last_action", {0, 0}}};
  };
  std::vector<float> out;
  ASSERT_TRUE(observation.build(values(1), out, error)) << error;
  ASSERT_EQ(out.size(), 30u);
  EXPECT_FLOAT_EQ(out[0], 0.25f);
  EXPECT_FLOAT_EQ(out[3], 0.25f) << "the history filled with the first";
  ASSERT_TRUE(observation.build(values(2), out, error));
  EXPECT_FLOAT_EQ(out[0], 0.25f) << "oldest";
  EXPECT_FLOAT_EQ(out[3], 0.5f) << "newest";
  // joint_vel: after 3 + 3 + 3 terms (x2 history) and joint_pos_rel (2 x 2).
  EXPECT_FLOAT_EQ(out[22], 1.0f);
  EXPECT_FLOAT_EQ(out[24], 2.0f);
  EXPECT_FALSE(observation.build({}, out, error));

  const auto targets = phPolicyTargets(spec, {100.0f, -1.0f});
  EXPECT_FLOAT_EQ(targets[0], 0.1f + 0.25f * 4.0f) << "clipped";
  EXPECT_FLOAT_EQ(targets[1], -1.0f - 0.25f);

  // The clipped action is also what the next step observes as last_action.
  const auto clipped = phPolicyClipAction(spec, {100.0f, NAN, -1.0f});
  ASSERT_EQ(clipped.size(), 3u);
  EXPECT_FLOAT_EQ(clipped[0], 4.0f);
  EXPECT_FLOAT_EQ(clipped[1], 0.0f) << "not finite";
  EXPECT_FLOAT_EQ(clipped[2], -1.0f);
}

TEST(PhLocomotionPolicy, GravityFollowsTheGyroAndSettlesOnTheAccelerometer) {
  PhGravityEstimate g;
  g.update(PhVector3f::Zero(), PhVector3f(0, 0, 9.81f), 0.02f);
  ASSERT_TRUE(g.valid());
  EXPECT_NEAR(g.projected().z(), -1.0f, 1e-6f);
  // Rolled 0.5 rad by the gyro, with the accelerometer shaken off one g.
  for (int i = 0; i < 25; ++i)
    g.update(PhVector3f(1.0f, 0, 0), PhVector3f(0, 0, 30.0f), 0.02f);
  EXPECT_NEAR(g.projected().y(), -std::sin(0.5f), 1e-3f);
  EXPECT_NEAR(g.projected().z(), -std::cos(0.5f), 1e-3f);
  // Then at rest, pitched: it settles where the accelerometer says.
  const PhVector3f pitched(-9.81f * std::sin(0.3f), 0, 9.81f * std::cos(0.3f));
  for (int i = 0; i < 500; ++i)
    g.update(PhVector3f::Zero(), pitched, 0.02f);
  EXPECT_NEAR(g.projected().x(), std::sin(0.3f), 1e-3f);
  EXPECT_NEAR(g.projected().y(), 0.0f, 1e-3f);
}

// ── The runtime ──────────────────────────────────────────────────────────

namespace {

// A policy that answers every observation with the same action, and says what
// it was given.
class FakePolicy final : public PhMlSession {
public:
  bool isValid() const override { return true; }
  std::vector<PhTensorSpec> inputSpecs() const override {
    return {{"obs", {1, 30}}};
  }
  std::vector<PhTensorSpec> outputSpecs() const override {
    return {{"actions", {1, 2}}};
  }
  PhTensorMap run(const PhTensorMap &inputs) override {
    const auto &obs = inputs.begin()->second;
    {
      std::lock_guard<std::mutex> lock(mutex);
      seen.assign(obs->floatData(), obs->floatData() + obs->elementCount());
    }
    ++runs;
    const float action[2] = {0.4f, -0.8f};
    return {{"actions", PhTensor::fromFloats({1, 2}, action)}};
  }
  std::map<std::string, std::string> metadata() const override {
    return contract();
  }
  static inline std::mutex mutex;
  static inline std::vector<float> seen;
  static inline std::atomic<int> runs{0};
};

class FakePolicyBackend final : public PhMlBackend {
public:
  std::string name() const override { return "fakepolicy"; }
  std::vector<std::string> supportedExtensions() const override {
    return {".fakepolicy"};
  }
  std::unique_ptr<PhMlSession> createSession(const PhModelDesc &) override {
    return std::make_unique<FakePolicy>();
  }
};

class FakeRobot final : public PhSensorSourceResource {
public:
  FakeRobot() {
    for (const char *name : {"hip", "knee"}) {
      auto actuator =
          std::make_shared<PhActuator>(PhActuatorType::Position, name);
      actuator->setFeedback(name == std::string("hip") ? 0.1f : -1.0f);
      actuators.push_back(actuator);
    }
    setActuators(actuators);
  }
  std::vector<std::shared_ptr<PhActuator>> actuators;
};

class FakeImu final : public PhSensorSourceResource {
public:
  FakeImu() {
    setSensors({imu});
    _feeder = std::jthread([this](std::stop_token stop) {
      while (!stop.stop_requested()) {
        PhImuFrame frame;
        frame.accel = PhVector3f(0, 0, 9.81f);
        frame.gyro = PhVector3f(0.4f, 0, 0);
        frame.hasAccel = frame.hasGyro = true;
        imu->publish(frame);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
    });
  }
  ~FakeImu() override { _feeder.request_stop(); }
  std::shared_ptr<PhImuSensor> imu = std::make_shared<PhImuSensor>("Imu");

private:
  std::jthread _feeder;
};

class PhLocomotionPolicyRuntime : public ::testing::Test {
protected:
  static bool _ready;
  static void SetUpTestSuite() {
    _ready = PhEngine::getInstance().initialize();
  }
  static void TearDownTestSuite() {
    if (_ready)
      PhEngine::getInstance().finalize();
  }
  void SetUp() override {
    if (!_ready)
      GTEST_SKIP() << "engine init failed";
    providers = std::make_unique<PhTestProviders>();
    providers->add(std::make_shared<FakePolicyBackend>());
  }
  void TearDown() override { providers.reset(); }
  std::unique_ptr<PhTestProviders> providers;
};

bool PhLocomotionPolicyRuntime::_ready = false;

} // namespace

// Standing by it commands nothing; active, it feeds the policy what the robot
// measures, as it was trained, and commands the default pose plus the scaled
// action, at the policy's period.
TEST_F(PhLocomotionPolicyRuntime, FeedsThePolicyAndCommandsTheJoints) {
  auto model = std::make_shared<PhModelResource>();
  model->loadSource("walk.fakepolicy");
  auto robot = std::make_shared<FakeRobot>();
  auto imu = std::make_shared<FakeImu>();
  PhLocomotionPolicyResource policy;
  policy.setModel(PhRef<PhModelResource>(model));
  policy.setDevice(PhRef<PhSensorSourceResource>(robot));
  policy.setImu(PhRef<PhSensorSourceResource>(imu));
  policy.setCommandX(2.0f); // past what it was trained on
  policy.enable();
  ASSERT_TRUE(waitFor([&] {
    return policy.getStatus().message.find("Standing by") != std::string::npos;
  })) << policy.getStatus().message;
  EXPECT_FALSE(robot->actuators[0]->hasTarget());

  policy.setActive(true);
  ASSERT_TRUE(waitFor([&] { return robot->actuators[0]->hasTarget(); }))
      << policy.getStatus().message;
  EXPECT_NEAR(robot->actuators[0]->target(), 0.1f + 0.25f * 0.4f, 1e-6f);
  EXPECT_NEAR(robot->actuators[1]->target(), -1.0f - 0.25f * 0.8f, 1e-6f);
  {
    std::lock_guard<std::mutex> lock(FakePolicy::mutex);
    ASSERT_EQ(FakePolicy::seen.size(), 30u);
    EXPECT_NEAR(FakePolicy::seen[0], 0.4f * 0.25f, 1e-6f) << "gyro, scaled";
    EXPECT_NEAR(FakePolicy::seen[12], 0.5f, 1e-6f) << "vx clamped to 0.5";
    EXPECT_NEAR(FakePolicy::seen[18], 0.0f, 1e-6f) << "at the default pose";
  }

  // About 50 steps a second.
  const int before = FakePolicy::runs;
  std::this_thread::sleep_for(std::chrono::milliseconds(500));
  EXPECT_NEAR(FakePolicy::runs - before, 25, 4);

  policy.setActive(false);
  const int stopped = FakePolicy::runs;
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  EXPECT_EQ(FakePolicy::runs, stopped);
  policy.disable();
}
