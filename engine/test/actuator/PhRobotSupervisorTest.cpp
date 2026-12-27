#include "core/PhHostClock.hpp"
#include "device/actuator/PhActuator.hpp"
#include "device/actuator/PhJointStates.hpp"
#include "resource/device/PhRobotSupervisorResource.hpp"
#include "resource/device/PhSimulatedImuResource.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <thread>

#include <gtest/gtest.h>

namespace {

// A servo bus that is not there: its servos are where they are told at once,
// and a thread reports them as joint states while it is `alive`, with the
// fault and the temperature a test sets.
class FakeBus : public PhSensorSourceResource {
public:
  explicit FakeBus(std::vector<std::string> names) {
    std::vector<std::shared_ptr<PhActuator>> actuators;
    for (const auto &name : names) {
      auto actuator = std::make_shared<PhActuator>(
          PhActuatorType::Position, name, PhActuatorRange{-3.0f, 3.0f});
      actuator->setFeedback(0.0f);
      std::weak_ptr<PhActuator> weak = actuator;
      actuator->setHandler([weak](float target) {
        if (auto a = weak.lock())
          a->setFeedback(target);
      });
      actuators.push_back(actuator);
    }
    setActuators(actuators);
    setSensors({joints});
    _feeder = std::jthread([this](std::stop_token stop) {
      while (!stop.stop_requested()) {
        if (alive) {
          PhJointStateFrame frame;
          frame.stamp.hostTimeNs = PhHostClock::now();
          // A frame short of its last joint while `shortFrames` counts down: a
          // servo that did not answer.
          const bool dropLast = shortFrames > 0;
          if (dropLast)
            --shortFrames;
          const auto all = this->actuators();
          for (const auto &actuator : all) {
            if (dropLast && actuator == all.back())
              break;
            PhJointState joint;
            joint.name = actuator->name();
            joint.position = actuator->feedback();
            joint.temperature = temperature;
            joint.voltage = 11.8f;
            joint.fault = actuator->name() == faulty ? 0x20u : 0u;
            frame.joints.push_back(joint);
          }
          joints->publish(std::move(frame));
          if (!dropLast)
            ++wholeFrames;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
    });
  }
  ~FakeBus() override { _feeder.request_stop(); }

  std::shared_ptr<PhJointStateSensor> joints =
      std::make_shared<PhJointStateSensor>("Joints", 8);
  std::atomic<bool> alive{true};
  std::atomic<float> temperature{30.0f};
  std::atomic<int> shortFrames{0}; // frames to send without the last joint
  std::atomic<int> wholeFrames{0}; // sent
  std::string faulty;              // set before a test looks

private:
  std::jthread _feeder;
};

bool eventually(const std::function<bool()> &condition, double seconds = 3.0) {
  const auto end =
      std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
  while (std::chrono::steady_clock::now() < end) {
    if (condition())
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return condition();
}

struct Rig {
  std::shared_ptr<FakeBus> front = std::make_shared<FakeBus>(
      std::vector<std::string>{"FL_hip_joint", "FL_thigh_joint"});
  std::shared_ptr<FakeBus> rear =
      std::make_shared<FakeBus>(std::vector<std::string>{"RL_hip_joint"});
  PhRobotSupervisorResource supervisor;

  Rig() {
    supervisor.setDevices({front, rear});
    supervisor.enable();
  }
  ~Rig() { supervisor.disable(); }

  bool ready() {
    return eventually([&] {
      return supervisor.status().message.find("waiting") == std::string::npos &&
             supervisor.status().message.find("3 joints") != std::string::npos;
    });
  }
  std::shared_ptr<PhActuator> inner(const std::string &name) {
    if (auto a = front->findActuator(name))
      return a;
    return rear->findActuator(name);
  }
};

} // namespace

// One device of the robot's actuators, from both buses; nothing passes until
// it is made Active, and then within the coupled limits.
TEST(PhRobotSupervisor, PassesCommandsOnlyWhenActiveAndClamped) {
  Rig rig;
  auto &s = rig.supervisor;
  ASSERT_EQ(s.actuators().size(), 3u);
  ASSERT_TRUE(rig.ready()) << s.status().message;
  EXPECT_EQ(s.mode(), PhRobotSupervisorMode::Damp);

  s.findActuator("RL_hip_joint")->command(0.4f);
  EXPECT_FALSE(rig.inner("RL_hip_joint")->hasTarget()) << "damped";

  s.setCoupledLimits("FL_hip_joint FL_thigh_joint 0.0 -1.0 2.0\n"
                     "FL_hip_joint FL_thigh_joint 0.5 -1.0 1.0\n");
  s.setMode(PhRobotSupervisorMode::Active);
  s.findActuator("RL_hip_joint")->command(0.4f);
  EXPECT_FLOAT_EQ(rig.inner("RL_hip_joint")->target(), 0.4f);

  s.findActuator("FL_hip_joint")->command(0.5f);
  s.findActuator("FL_thigh_joint")->command(2.5f);
  EXPECT_FLOAT_EQ(rig.inner("FL_thigh_joint")->target(), 1.0f);
  s.findActuator("FL_hip_joint")->command(0.25f);
  s.findActuator("FL_thigh_joint")->command(2.5f);
  EXPECT_NEAR(rig.inner("FL_thigh_joint")->target(), 1.5f, 1e-5f)
      << "halfway between the rows";
  // The proxy shows what the servo measured.
  EXPECT_TRUE(eventually([&] {
    return std::abs(s.findActuator("FL_thigh_joint")->feedback() - 1.5f) <
           1e-5f;
  }));
}

// A commander that stops: Hold, which goes to the hold pose; Active is refused
// until the trip is cleared.
TEST(PhRobotSupervisor, NoCommandsHoldsAndATripMustBeCleared) {
  Rig rig;
  auto &s = rig.supervisor;
  ASSERT_TRUE(rig.ready());
  s.setCommandTimeout(0.1f);
  s.setHoldPose("FL_thigh_joint 0.8\n");
  s.setHoldSpeed(20.0f);
  s.setMode(PhRobotSupervisorMode::Active);
  s.findActuator("FL_hip_joint")->command(0.2f);

  ASSERT_TRUE(eventually([&] { return !s.trip().empty(); }));
  EXPECT_NE(s.trip().find("no command"), std::string::npos);
  EXPECT_EQ(s.mode(), PhRobotSupervisorMode::Hold);
  EXPECT_TRUE(eventually([&] {
    return std::abs(rig.inner("FL_thigh_joint")->target() - 0.8f) < 1e-4f;
  }));
  EXPECT_NEAR(rig.inner("FL_hip_joint")->target(), 0.2f, 1e-5f)
      << "not in the pose: held where it was";
  EXPECT_EQ(s.status().actions, std::vector<std::string>{"clearTrip"});

  s.setMode(PhRobotSupervisorMode::Active);
  EXPECT_EQ(s.mode(), PhRobotSupervisorMode::Hold) << "refused";
  EXPECT_TRUE(s.clearTrip());
  EXPECT_TRUE(s.trip().empty());
  s.setMode(PhRobotSupervisorMode::Active);
  EXPECT_EQ(s.mode(), PhRobotSupervisorMode::Active);
}

// A faulted or overheated servo: Hold, then limp once there.
TEST(PhRobotSupervisor, AFaultHoldsThenDamps) {
  Rig rig;
  auto &s = rig.supervisor;
  ASSERT_TRUE(rig.ready());
  s.setHoldPose("FL_thigh_joint 0.3\n");
  s.setHoldSpeed(20.0f);
  s.setCommandTimeout(0.0f);
  s.setMode(PhRobotSupervisorMode::Active);
  s.findActuator("FL_thigh_joint")->command(-0.5f);
  rig.front->temperature = 70.0f;

  ASSERT_TRUE(eventually([&] {
    return s.mode() == PhRobotSupervisorMode::Damp;
  })) << s.status().message;
  EXPECT_NE(s.trip().find("70 C"), std::string::npos);
  EXPECT_TRUE(rig.inner("FL_thigh_joint")->released());
  EXPECT_TRUE(rig.inner("RL_hip_joint")->released());
  EXPECT_FALSE(s.clearTrip()) << "still hot";
  rig.front->temperature = 40.0f;
  EXPECT_TRUE(eventually([&] { return s.clearTrip(); }));
}

// A warm servo is warned of, not tripped for: `warnings` says so while it
// lasts.
TEST(PhRobotSupervisor, WarningsSayWhatIsWarnedOfNow) {
  Rig rig;
  auto &s = rig.supervisor;
  ASSERT_TRUE(rig.ready());
  EXPECT_EQ(s.warnings(), "");
  rig.front->temperature = 60.0f;
  ASSERT_TRUE(eventually([&] { return !s.warnings().empty(); }));
  EXPECT_NE(s.warnings().find("60 C"), std::string::npos) << s.warnings();
  EXPECT_EQ(s.trip(), "");
  rig.front->temperature = 40.0f;
  EXPECT_TRUE(eventually([&] { return s.warnings().empty(); }));
}

// A bus that goes quiet, or an e-stop: limp at once.
TEST(PhRobotSupervisor, ASilentBusAndAnEstopDamp) {
  Rig rig;
  auto &s = rig.supervisor;
  ASSERT_TRUE(rig.ready());
  s.setCommandTimeout(0.0f);
  s.setMode(PhRobotSupervisorMode::Active);
  s.findActuator("RL_hip_joint")->command(0.1f);

  rig.rear->alive = false;
  ASSERT_TRUE(eventually([&] { return !s.trip().empty(); }));
  EXPECT_NE(s.trip().find("not hearing"), std::string::npos);
  EXPECT_EQ(s.mode(), PhRobotSupervisorMode::Damp);
  EXPECT_TRUE(
      eventually([&] { return rig.inner("RL_hip_joint")->released(); }));
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  EXPECT_FALSE(s.clearTrip());
  rig.rear->alive = true;
  EXPECT_TRUE(eventually([&] { return s.clearTrip(); }));

  s.setMode(PhRobotSupervisorMode::Active);
  s.findActuator("RL_hip_joint")->command(0.1f);
  EXPECT_FALSE(rig.inner("RL_hip_joint")->released());
  s.estop();
  EXPECT_EQ(s.mode(), PhRobotSupervisorMode::Damp);
  EXPECT_TRUE(
      eventually([&] { return rig.inner("RL_hip_joint")->released(); }));
  EXPECT_TRUE(s.clearTrip());
  EXPECT_EQ(s.mode(), PhRobotSupervisorMode::Hold);
}

// A servo that misses a reply or a few is not a bus that is gone: up to
// `missedFrames` short frames in a row pass; more damp the robot.
TEST(PhRobotSupervisor, AFewMissedRepliesAreNotALostBus) {
  Rig rig;
  auto &s = rig.supervisor;
  ASSERT_TRUE(rig.ready());
  s.setCommandTimeout(0.0f);
  s.setStaleTimeout(5.0f); // a late bus is not what is asked here
  s.setMode(PhRobotSupervisorMode::Active);
  EXPECT_EQ(s.missedFrames(), 3);

  for (int round = 0; round < 5; ++round) {
    rig.front->shortFrames = 3;
    ASSERT_TRUE(eventually([&] { return rig.front->shortFrames == 0; }));
    // A whole one between, however late the bus is.
    const int whole = rig.front->wholeFrames;
    ASSERT_TRUE(eventually([&] { return rig.front->wholeFrames > whole; }));
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
  }
  EXPECT_EQ(s.trip(), "");
  EXPECT_EQ(s.mode(), PhRobotSupervisorMode::Active);

  rig.front->shortFrames = 4;
  ASSERT_TRUE(eventually([&] { return !s.trip().empty(); }));
  EXPECT_NE(s.trip().find("frames in a row"), std::string::npos) << s.trip();
  EXPECT_EQ(s.mode(), PhRobotSupervisorMode::Damp);
  // Whole frames again: the cause is gone, the trip can be cleared.
  EXPECT_TRUE(eventually([&] { return s.clearTrip(); }));

  s.setMissedFrames(0);
  s.setMode(PhRobotSupervisorMode::Active);
  rig.front->shortFrames = 1;
  ASSERT_TRUE(eventually([&] { return !s.trip().empty(); }));
}

namespace {

// An IMU on the body that reads `accel` (m/s^2, +9.81 up at rest) and `gyro`
// for `seconds`, a sample every 5 ms, as a 200 Hz IMU board does.
void feel(PhSimulatedImuResource &imu, PhVector3f accel, PhVector3f gyro,
          double seconds) {
  const auto sensor = imu.find<PhImuSensor>();
  const auto end =
      std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
  while (std::chrono::steady_clock::now() < end) {
    PhImuFrame frame;
    frame.accel = accel;
    frame.gyro = gyro;
    frame.hasAccel = frame.hasGyro = true;
    sensor->publish(std::move(frame));
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
}

} // namespace

// A drop, a landing or a hard step reads on the accelerometer as anything but
// one g down; the body is still level, and the gyro says it never turned.
TEST(PhRobotSupervisor, ADropOrAnImpactIsNotAFall) {
  Rig rig;
  auto &s = rig.supervisor;
  auto imu = std::make_shared<PhSimulatedImuResource>();
  s.setImu(std::static_pointer_cast<PhSensorSourceResource>(imu));
  ASSERT_TRUE(rig.ready());
  const PhVector3f still(0.0f, 0.0f, 0.0f);
  feel(*imu, {0.0f, 0.0f, 9.81f}, still, 0.2);   // standing
  feel(*imu, {0.0f, 0.0f, 0.1f}, still, 0.1);    // falling 5 cm
  feel(*imu, {18.0f, 0.0f, 25.0f}, still, 0.05); // landing on a slant
  feel(*imu, {-6.0f, 4.0f, 3.0f}, still, 0.05);  // and bouncing
  feel(*imu, {0.0f, 0.0f, 9.81f}, still, 0.2);
  EXPECT_TRUE(s.trip().empty()) << s.trip();
}

// Lying on its side: the accelerometer reads one g along y for good, which
// pulls the estimate over within a second or two.
TEST(PhRobotSupervisor, LyingOnItsSideIsAFall) {
  Rig rig;
  auto &s = rig.supervisor;
  auto imu = std::make_shared<PhSimulatedImuResource>();
  s.setImu(std::static_pointer_cast<PhSensorSourceResource>(imu));
  s.setMaxTilt(60.0f);
  ASSERT_TRUE(rig.ready());
  feel(*imu, {0.0f, 0.0f, 9.81f}, PhVector3f::Zero(), 0.2);
  std::jthread side(
      [&] { feel(*imu, {0.0f, 9.81f, 0.0f}, PhVector3f::Zero(), 3.0); });
  EXPECT_TRUE(eventually([&] { return !s.trip().empty(); }, 3.0));
  EXPECT_NE(s.trip().find("tilted"), std::string::npos) << s.trip();
  EXPECT_EQ(s.mode(), PhRobotSupervisorMode::Damp);
}

// Standing up from a fall is asked for on purpose: while standingUp is set the
// tilt neither trips nor keeps the fall's trip from clearing, and commands
// pass; set back with the robot still down, it is a fall again.
TEST(PhRobotSupervisor, StandingUpWorksFromAFall) {
  Rig rig;
  auto &s = rig.supervisor;
  auto imu = std::make_shared<PhSimulatedImuResource>();
  s.setImu(std::static_pointer_cast<PhSensorSourceResource>(imu));
  s.setMaxTilt(60.0f);
  s.setCommandTimeout(0.0f); // nothing commands here
  ASSERT_TRUE(rig.ready());
  feel(*imu, {0.0f, 0.0f, 9.81f}, PhVector3f::Zero(), 0.2);
  std::jthread side(
      [&] { feel(*imu, {0.0f, 9.81f, 0.0f}, PhVector3f::Zero(), 6.0); });
  ASSERT_TRUE(eventually([&] { return !s.trip().empty(); }, 3.0));
  EXPECT_FALSE(s.clearTrip()); // still lying there

  s.setStandingUp(true);
  EXPECT_TRUE(eventually([&] { return s.clearTrip(); }, 1.0));
  s.setMode(PhRobotSupervisorMode::Active);
  EXPECT_EQ(s.mode(), PhRobotSupervisorMode::Active);
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  EXPECT_TRUE(s.trip().empty()) << s.trip();

  s.setStandingUp(false);
  EXPECT_TRUE(eventually([&] { return !s.trip().empty(); }, 1.0));
  EXPECT_NE(s.trip().find("tilted"), std::string::npos) << s.trip();
}
