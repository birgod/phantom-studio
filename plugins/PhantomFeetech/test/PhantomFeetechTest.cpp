#include <device/actuator/PhJointStates.hpp>
#include <os/PhProcess.hpp>
#include "PhFeetechBusResource.hpp"
#include "PhFeetechServos.hpp"
#include "PhStsBus.hpp"
#include "PhStsVirtualServos.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <numbers>
#include <thread>

#include <gtest/gtest.h>

#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace {

constexpr float kPi = std::numbers::pi_v<float>;

std::string bytes(std::initializer_list<int> values) {
  std::string out;
  for (const int v : values)
    out += static_cast<char>(v);
  return out;
}

bool eventually(const std::function<bool()> &condition) {
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(3);
  while (std::chrono::steady_clock::now() < end) {
    if (condition())
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return condition();
}

} // namespace

// ── Protocol ─────────────────────────────────────────────────────────────

// As Feetech's manual spells them out.
TEST(PhStsProtocol, PacketsAreFramedAndSummed) {
  EXPECT_EQ(phStsPacket(1, PhStsInstruction::Ping),
            bytes({0xFF, 0xFF, 0x01, 0x02, 0x01, 0xFB}));
  const uint8_t read[] = {PhStsRegister::PresentPosition, 2};
  EXPECT_EQ(phStsPacket(1, PhStsInstruction::Read, read),
            bytes({0xFF, 0xFF, 0x01, 0x04, 0x02, 0x38, 0x02, 0xBE}));
  EXPECT_EQ(phStsSyncWrite(PhStsRegister::GoalPosition, 2,
                           {{1, {0x00, 0x08}}, {2, {0xFF, 0x0F}}}),
            bytes({0xFF, 0xFF, 0xFE, 0x0A, 0x83, 0x2A, 0x02, 0x01, 0x00, 0x08,
                   0x02, 0xFF, 0x0F, 0x2F}));
}

// Whatever the reads cut it into, with noise and a damaged packet around it.
TEST(PhStsProtocol, StatusPacketsComeOutOfAStream) {
  const std::string good = bytes(
      {0xFF, 0xFF, 0x03, 0x04, 0x00, 0x00, 0x08, 0xF0}); // id 3: position 2048
  std::string damaged = good;
  damaged[6] = 0x09;
  const std::string stream = bytes({0x12, 0xFF}) + damaged + good;

  std::string buffer;
  PhStsStatus status;
  int corrupt = 0;
  bool got = false;
  for (const char c : stream) {
    buffer += c;
    if (phStsTakeStatus(buffer, status, &corrupt)) {
      EXPECT_FALSE(got) << "one packet only";
      got = true;
    }
  }
  ASSERT_TRUE(got);
  EXPECT_EQ(status.id, 3);
  EXPECT_EQ(status.error, 0);
  ASSERT_EQ(status.parameters.size(), 2u);
  EXPECT_EQ(phStsWord(status.parameters[0], status.parameters[1]), 2048);
  EXPECT_EQ(corrupt, 1);
  EXPECT_TRUE(buffer.empty());
}

TEST(PhStsProtocol, SignedValuesAreMagnitudeAndSignBit) {
  EXPECT_EQ(phStsEncodeSigned(-100, 15), 0x8064);
  EXPECT_EQ(phStsDecodeSigned(0x8064, 15), -100);
  EXPECT_EQ(phStsDecodeSigned(0x0064, 15), 100);
  EXPECT_EQ(phStsEncodeSigned(5000, 10), 1023) << "clamped to the magnitude";
  EXPECT_EQ(phStsErrorText(PhStsError::Load | PhStsError::Temperature),
            "overheated, overload");
}

// ── Servo list ───────────────────────────────────────────────────────────

TEST(PhFeetechServos, ParsesTheListAndSaysWhatItSkipped) {
  std::vector<std::string> errors;
  const auto servos = phFeetechParseServos(
      "# LeKiwi\n"
      "1 arm_shoulder_pan\n"
      "2 arm_shoulder_lift reverse zero=1980 min=-1.5 max=1.5  # calibrated\n"
      "\n"
      "7 base_left_wheel velocity\n"
      "7 twice\n"
      "300 too_big\n"
      "8 base_back_wheel sideways\n"
      "9 gripper torque=1\n"
      "10 crusher torque=1.5\n",
      &errors);
  ASSERT_EQ(servos.size(), 4u);
  EXPECT_EQ(servos[0].name, "arm_shoulder_pan");
  EXPECT_EQ(servos[0].zero, 2048);
  EXPECT_TRUE(servos[1].reversed);
  EXPECT_EQ(servos[1].zero, 1980);
  EXPECT_FLOAT_EQ(*servos[1].min, -1.5f);
  EXPECT_TRUE(servos[2].velocity);
  EXPECT_FLOAT_EQ(*servos[3].torque, 1.0f);
  EXPECT_FALSE(servos[0].torque);
  EXPECT_EQ(errors.size(), 4u);
}

TEST(PhFeetechServos, AnglesAreRadiansFromZeroTheServosWayRound) {
  PhFeetechServo servo;
  servo.zero = 1000;
  EXPECT_FLOAT_EQ(servo.angleOf(1000), 0.0f);
  EXPECT_NEAR(servo.angleOf(1000 + 1024), kPi / 2, 1e-5f);
  EXPECT_EQ(servo.stepsFor(kPi / 2), 2024);
  EXPECT_EQ(servo.stepsFor(-kPi), 0) << "clamped to the turn";
  servo.reversed = true;
  EXPECT_NEAR(servo.angleOf(1000 + 1024), -kPi / 2, 1e-5f);
  EXPECT_EQ(servo.stepsFor(-kPi / 2), 2024);
  EXPECT_EQ(servo.stepsPerSecondFor(100.0f), -kPhFeetechMaxSpeed);
  // The reach from this zero: 1000 steps down, 3095 up -- reversed.
  EXPECT_NEAR(servo.highest(), 1000 * 2 * kPi / 4096, 1e-4f);
  EXPECT_NEAR(servo.lowest(), -3095 * 2 * kPi / 4096, 1e-4f);
  servo.max = 0.5f;
  EXPECT_FLOAT_EQ(servo.highest(), 0.5f);
}

// A belt between the servo and its joint: the joint's radians, the servo
// turning `ratio` times as far.
TEST(PhFeetechServos, ARatioTurnsTheServoThatManyTimesTheJoint) {
  std::vector<std::string> errors;
  const auto servos = phFeetechParseServos(
      "3 FL_calf_joint ratio=1.25 p=32 d=8 zero=3900 min=-2.6 max=-0.6\n"
      "4 bad ratio=0\n5 worse p=300\n",
      &errors);
  ASSERT_EQ(servos.size(), 1u);
  EXPECT_EQ(errors.size(), 2u);
  const PhFeetechServo &calf = servos[0];
  EXPECT_FLOAT_EQ(calf.ratio, 1.25f);
  EXPECT_EQ(calf.p, 32);
  EXPECT_EQ(calf.d, 8);
  EXPECT_FALSE(calf.i);
  // A quarter turn of the joint is 1.25 quarter turns of the servo.
  EXPECT_EQ(calf.stepsFor(-kPi / 2), 3900 - 1280);
  EXPECT_NEAR(calf.angleOf(3900 - 1280), -kPi / 2, 1e-4f);
  EXPECT_NEAR(calf.speedOf(1280), kPi / 2, 1e-4f);
  EXPECT_FLOAT_EQ(calf.lowest(), -2.6f);
  EXPECT_FLOAT_EQ(calf.highest(), -0.6f);
  // A turn of the servo is only 2pi / 1.25 of the joint: with its zero in the
  // middle of the turn, a knee could not fold to -2.6.
  const auto middle = phFeetechParseServos("3 calf ratio=1.25 min=-2.6\n");
  EXPECT_NEAR(middle[0].lowest(), -kPi / 1.25f, 2e-3f);
}

TEST(PhFeetechServos, ZerosAreWrittenIntoTheListAsItWas) {
  const std::string list = "# arm\n"
                           "1 pan zero=10  # old\n"
                           "2 lift reverse\n"
                           "7 wheel velocity\n";
  EXPECT_EQ(phFeetechSetZeros(list, {{1, 2000}, {2, 2100}}),
            "# arm\n"
            "1 pan zero=2000  # old\n"
            "2 lift reverse zero=2100\n"
            "7 wheel velocity\n");
}

// ── Bus ──────────────────────────────────────────────────────────────────

class PhStsBusTest : public ::testing::Test {
protected:
  std::shared_ptr<PhStsVirtualServos> servos =
      std::make_shared<PhStsVirtualServos>();
  PhStsVirtualTransport transport{servos};
  PhStsBus bus{transport};
};

TEST_F(PhStsBusTest, AsksAndIsAnswered) {
  servos->add(1, 1234);
  EXPECT_EQ(bus.ping(1), PhStsBus::Result::Ok);
  EXPECT_EQ(bus.ping(2), PhStsBus::Result::NoReply);
  uint16_t value = 0;
  ASSERT_EQ(bus.read16(1, PhStsRegister::ModelNumber, value),
            PhStsBus::Result::Ok);
  EXPECT_EQ(value, PhStsVirtualServos::kModel);
  ASSERT_EQ(bus.read16(1, PhStsRegister::PresentPosition, value),
            PhStsBus::Result::Ok);
  EXPECT_EQ(value, 1234);
  EXPECT_EQ(bus.write8(1, PhStsRegister::Acceleration, 50),
            PhStsBus::Result::Ok);
  EXPECT_EQ(servos->reg(1, PhStsRegister::Acceleration), 50);
}

// An adapter that hears itself: the echo is not the answer.
TEST_F(PhStsBusTest, AnEchoIsNotTakenForTheAnswer) {
  servos->add(1, 1234);
  servos->setEcho(true);
  uint16_t value = 0;
  ASSERT_EQ(bus.read16(1, PhStsRegister::PresentPosition, value),
            PhStsBus::Result::Ok);
  EXPECT_EQ(value, 1234);
  EXPECT_EQ(bus.ping(1), PhStsBus::Result::Ok);
  std::map<uint8_t, std::vector<uint8_t>> data;
  const uint8_t ids[] = {1};
  EXPECT_EQ(bus.syncRead(PhStsRegister::PresentPosition, 2, ids, data),
            PhStsBus::Result::Ok);
}

TEST_F(PhStsBusTest, EepromIsWrittenUnlockedAndLockedAgain) {
  servos->add(1);
  EXPECT_EQ(bus.write8(1, PhStsRegister::OperatingMode, 1),
            PhStsBus::Result::Ok);
  EXPECT_EQ(servos->reg(1, PhStsRegister::OperatingMode), 0)
      << "locked: not stored";
  EXPECT_EQ(bus.writeEeprom8(1, PhStsRegister::OperatingMode, 1),
            PhStsBus::Result::Ok);
  EXPECT_EQ(servos->reg(1, PhStsRegister::OperatingMode), 1);
  EXPECT_EQ(servos->reg(1, PhStsRegister::Lock), 1);

  // A new id answers as itself, locked again under it.
  EXPECT_EQ(bus.writeEeprom8(1, PhStsRegister::Id, 7), PhStsBus::Result::Ok);
  EXPECT_FALSE(servos->has(1));
  EXPECT_EQ(bus.ping(7), PhStsBus::Result::Ok);
  EXPECT_EQ(servos->reg(7, PhStsRegister::Lock), 1);
}

TEST_F(PhStsBusTest, SyncReadSaysWhoDidNotAnswer) {
  servos->add(1, 100);
  servos->add(2, 200);
  servos->add(3, 300);
  servos->setSilent(2, true);
  const uint8_t ids[] = {1, 2, 3};
  std::map<uint8_t, std::vector<uint8_t>> data;
  EXPECT_EQ(bus.syncRead(PhStsRegister::PresentPosition, 2, ids, data),
            PhStsBus::Result::NoReply);
  ASSERT_EQ(data.size(), 2u);
  EXPECT_EQ(phStsWord(data[3][0], data[3][1]), 300);
  servos->setSilent(2, false);
  EXPECT_EQ(bus.syncRead(PhStsRegister::PresentPosition, 2, ids, data),
            PhStsBus::Result::Ok);
  EXPECT_EQ(phStsWord(data[2][0], data[2][1]), 200);
}

// ── Device ───────────────────────────────────────────────────────────────

namespace {

class VirtualBusResource : public PhFeetechBusResource {
public:
  std::shared_ptr<PhStsVirtualServos> servos =
      std::make_shared<PhStsVirtualServos>();
  std::atomic<int> guards{0};
  std::atomic<int> guardedServos{0};
  ~VirtualBusResource() override { stopDriver(); }

protected:
  std::unique_ptr<PhStsTransport> openTransport(const std::string &,
                                                int) override {
    if (servos->unplugged())
      return nullptr;
    return std::make_unique<PhStsVirtualTransport>(servos);
  }
  std::unique_ptr<PhProcess>
  startGuard(const std::string &, int,
             const std::vector<PhFeetechServo> &list) override {
    ++guards;
    guardedServos = static_cast<int>(list.size());
    return nullptr;
  }
};

constexpr const char *kArmAndWheel = "1 shoulder zero=1000\n"
                                     "2 elbow reverse\n"
                                     "7 wheel velocity\n";

} // namespace

// Only what answered, as soon as the bus is up.
TEST(PhFeetechBusResource, GuardsTheServosThatAnswered) {
  VirtualBusResource device;
  device.servos->add(1);
  device.servos->add(7);
  device.setPort("virtual");
  device.setServos(kArmAndWheel); // lists 2 as well
  device.enable();
  ASSERT_TRUE(eventually([&] { return device.isStreaming(); }));
  EXPECT_EQ(device.guards, 1);
  EXPECT_EQ(device.guardedServos, 2);
  device.disable();
}

TEST(PhFeetechBusResource,
     AWheelNotToldAgainStopsAndATurnedOffTimeoutLetsItRun) {
  VirtualBusResource device;
  device.servos->add(7);
  device.setPort("virtual");
  device.setServos("7 wheel velocity\n");
  device.setCommandTimeout(0.1f);
  device.enable();
  ASSERT_TRUE(eventually([&] { return device.isStreaming(); }));
  auto wheel = device.findActuator("wheel");
  const auto goal = [&] {
    return device.servos->reg16(7, PhStsRegister::GoalVelocity);
  };

  // Renewed, it runs on past the timeout.
  wheel->command(1.0f);
  ASSERT_TRUE(eventually([&] { return goal() != 0; }));
  for (int i = 0; i < 10; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    wheel->command(1.0f);
    EXPECT_NE(goal(), 0);
  }

  // Not renewed, it stops, says so, and the target still says what was asked.
  EXPECT_TRUE(eventually([&] { return goal() == 0; }));
  EXPECT_FLOAT_EQ(wheel->target(), 1.0f);
  EXPECT_NE(device.getStatus().message.find("stopped, no command: 7"),
            std::string::npos);

  // A new command takes up again.
  wheel->command(1.0f);
  EXPECT_TRUE(eventually([&] { return goal() != 0; }));

  device.setCommandTimeout(0.0f);
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  EXPECT_NE(goal(), 0);
  device.disable();
}

// The program itself. Its port does not exist here, so what shows is whether
// it went for it.
TEST(PhFeetechGuard, WaitsForAsLongAsTheProcessLives) {
  PhProcess guard;
#if defined(_WIN32)
  const auto self = static_cast<unsigned long>(GetCurrentProcessId());
#else
  const auto self = static_cast<unsigned long>(getpid());
#endif
  ASSERT_TRUE(guard.start(PH_FEETECH_GUARD, {std::to_string(self),
                                             "no-such-port", "1000000", "w7"}));
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  EXPECT_TRUE(guard.isRunning());
}

TEST(PhFeetechGuard, GoesForThePortOnceTheProcessIsGone) {
  PhProcess guard;
  ASSERT_TRUE(guard.start(PH_FEETECH_GUARD,
                          {"0", "no-such-port", "1000000", "w7", "1"}));
  int code = -1;
  ASSERT_TRUE(guard.waitForFinished(std::chrono::seconds(6), code));
  EXPECT_EQ(code, 1); // tried for a while, and the port was not there
}

TEST(PhFeetechGuard, RefusesWhatItCannotRead) {
  PhProcess guard;
  ASSERT_TRUE(guard.start(PH_FEETECH_GUARD, {"0", "port", "1000000", "wheel"}));
  int code = -1;
  ASSERT_TRUE(guard.waitForFinished(std::chrono::seconds(3), code));
  EXPECT_EQ(code, 2);
}

TEST(PhFeetechBusResource, OffersAnActuatorPerServoNamedAsListed) {
  VirtualBusResource device;
  device.setServos(kArmAndWheel);
  const auto actuators = device.getActuators();
  ASSERT_EQ(actuators.size(), 3u);
  EXPECT_EQ(actuators[0]->name(), "shoulder");
  EXPECT_EQ(actuators[0]->type(), PhActuatorType::Position);
  EXPECT_EQ(actuators[2]->type(), PhActuatorType::Velocity);
  // A new calibration keeps the actuator, for whoever holds it.
  device.setServos("1 shoulder zero=2000\n2 elbow reverse\n7 wheel velocity\n");
  EXPECT_EQ(device.getActuators()[0], actuators[0]);
}

TEST(PhFeetechBusResource, ReadsWhereServosAreAndHoldsOnlyWhenTold) {
  VirtualBusResource device;
  device.servos->add(1, 1000 + 512); // 45 degrees past its zero
  device.servos->add(2, 2048);
  device.servos->add(7);
  device.setPort("virtual");
  device.setServos(kArmAndWheel);
  device.enable();

  ASSERT_TRUE(eventually([&] { return device.isStreaming(); }));
  auto shoulder = device.findActuator("shoulder");
  auto elbow = device.findActuator("elbow");
  auto wheel = device.findActuator("wheel");
  ASSERT_TRUE(eventually([&] { return shoulder->hasFeedback(); }));
  EXPECT_NEAR(shoulder->feedback(), kPi / 4, 1e-3f);

  // Set up as listed: the wheel turns, nobody waits before answering.
  EXPECT_EQ(device.servos->reg(7, PhStsRegister::OperatingMode),
            static_cast<uint8_t>(PhStsMode::Velocity));
  EXPECT_EQ(device.servos->reg(1, PhStsRegister::ReturnDelay), 0);
  // Limp until commanded.
  EXPECT_EQ(device.servos->reg(1, PhStsRegister::TorqueEnable), 0);

  elbow->command(kPi / 2); // reversed: a quarter turn down from 2048
  wheel->command(-1.0f);
  ASSERT_TRUE(eventually([&] {
    return device.servos->reg(2, PhStsRegister::TorqueEnable) == 1 &&
           device.servos->reg16(2, PhStsRegister::PresentPosition) == 1024;
  }));
  EXPECT_EQ(device.servos->reg(1, PhStsRegister::TorqueEnable), 0)
      << "never commanded";
  ASSERT_TRUE(eventually([&] {
    return std::abs(elbow->feedback() - kPi / 2) < 1e-3f &&
           std::abs(wheel->feedback() + 1.0f) < 2e-3f;
  }));
  EXPECT_EQ(phStsDecodeSigned(
                device.servos->reg16(7, PhStsRegister::GoalVelocity), 15),
            -652); // 1 rad/s is 651.9 steps/s

  // Let go: the wheel stops, everything limp.
  device.disable();
  EXPECT_FALSE(device.isStreaming());
  EXPECT_EQ(device.servos->reg16(7, PhStsRegister::GoalVelocity), 0);
  EXPECT_EQ(device.servos->reg(2, PhStsRegister::TorqueEnable), 0);
  EXPECT_EQ(device.servos->reg(7, PhStsRegister::TorqueEnable), 0);
  EXPECT_FALSE(elbow->hasTarget());
}

// A wheel's position goes round 0..4095; where it has got to is counted on.
TEST(PhFeetechBusResource, AWheelIsCountedOnPastTheTurn) {
  VirtualBusResource device;
  device.servos->add(7, 4000);
  device.setPort("virtual");
  device.setServos("7 wheel velocity reverse\n");
  device.enable();
  auto wheel = device.findActuator("wheel");
  ASSERT_TRUE(eventually([&] { return wheel->hasPosition(); }));
  EXPECT_FLOAT_EQ(wheel->position(), 0.0f) << "from where the bus opened";
  for (const uint16_t steps : {4090, 10, 100}) {
    device.servos->setReg16(7, PhStsRegister::PresentPosition, steps);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  // 196 steps on, reversed.
  ASSERT_TRUE(eventually([&] {
    return std::abs(wheel->position() + 196 * 2 * kPi / 4096) < 1e-4f;
  })) << wheel->position();
  device.disable();
}

// Left holding by another program: it holds where it is, not where it was
// last sent.
TEST(PhFeetechBusResource, AServoFoundHoldingHoldsWhereItIs) {
  VirtualBusResource device;
  device.servos->add(1, 1500);
  device.servos->setReg(1, PhStsRegister::TorqueEnable, 1);
  device.servos->setReg16(1, PhStsRegister::GoalPosition, 3000);
  device.setPort("virtual");
  device.setServos("1 shoulder\n");
  device.enable();
  ASSERT_TRUE(eventually([&] { return device.isStreaming(); }));
  EXPECT_EQ(device.servos->reg16(1, PhStsRegister::GoalPosition), 1500);
  device.disable();
}

TEST(PhFeetechBusResource, SaysWhatIsMissingAndComesBackAfterAnUnplug) {
  VirtualBusResource device;
  device.servos->add(1);
  device.setPort("virtual");
  device.setServos("1 shoulder\n2 elbow\n");
  device.enable();
  ASSERT_TRUE(eventually([&] {
    return device.getStatus().message.find("not found: 2") != std::string::npos;
  })) << device.getStatus().message;

  device.servos->setUnplugged(true);
  ASSERT_TRUE(eventually([&] { return !device.isStreaming(); }));
  device.servos->setUnplugged(false);
  ASSERT_TRUE(eventually([&] { return device.isStreaming(); }))
      << device.getStatus().message;
  device.disable();
}

// What a supervisor watches and a test rig logs: every servo's state each
// cycle, in the joint's units and sense.
TEST(PhFeetechBusResource, PublishesEachServosStateAsJoints) {
  VirtualBusResource device;
  device.servos->add(1, 2048 + 512);
  device.servos->add(2, 2048);
  device.servos->setReg16(1, PhStsRegister::PresentLoad,
                          phStsEncodeSigned(250, 10));
  device.servos->setReg16(1, PhStsRegister::PresentCurrent, 100);
  device.servos->setReg(1, PhStsRegister::PresentTemperature, 41);
  device.servos->setReg(1, PhStsRegister::PresentVoltage, 118);
  device.setPort("virtual");
  device.setServos("1 knee reverse ratio=2\n2 hip\n");
  device.enable();
  auto sensor = device.find<PhJointStateSensor>("Joints");
  ASSERT_TRUE(sensor);
  ASSERT_TRUE(eventually([&] {
    const auto frame = sensor->latest();
    return frame && frame->joints.size() == 2;
  }));
  const PhJointState knee = sensor->latest()->joints[0];
  EXPECT_EQ(knee.name, "knee");
  EXPECT_NEAR(knee.position, -kPi / 4 / 2, 1e-4f) << "reversed, through 2:1";
  EXPECT_NEAR(knee.load, -0.25f, 1e-6f) << "the joint's sense";
  EXPECT_NEAR(knee.current, -0.65f, 1e-5f);
  EXPECT_FLOAT_EQ(knee.temperature, 41.0f);
  EXPECT_NEAR(knee.voltage, 11.8f, 1e-5f);
  EXPECT_TRUE(std::isnan(knee.goal)) << "never commanded";
  EXPECT_TRUE(std::isnan(knee.effort));
  EXPECT_EQ(knee.fault, 0u);

  device.findActuator("hip")->command(0.5f);
  ASSERT_TRUE(eventually([&] {
    return std::abs(sensor->latest()->joints[1].goal - 0.5f) < 1e-6f;
  }));
  device.disable();
}

// The servo's protection is undone by its next goal, which clears its fault:
// a faulted servo is sent none until someone resets it, bus reopened or not.
TEST(PhFeetechBusResource, AFaultedServoIsNotCommandedUntilReset) {
  VirtualBusResource device;
  device.servos->add(1);
  device.servos->add(2);
  device.setPort("virtual");
  device.setServos("1 knee\n2 hip\n");
  device.enable();
  ASSERT_TRUE(eventually([&] { return device.isStreaming(); }));
  auto knee = device.findActuator("knee");
  auto hip = device.findActuator("hip");
  const auto goal = [&](uint8_t id) {
    return device.servos->reg16(id, PhStsRegister::GoalPosition);
  };

  knee->command(0.0f);
  ASSERT_TRUE(eventually([&] { return goal(1) == 2048; }));
  device.servos->setFault(1, PhStsError::Load);
  ASSERT_TRUE(eventually([&] {
    return device.getStatus().severity == PhSeverity::Error;
  })) << device.getStatus().message;
  EXPECT_EQ(device.getStatus().actions,
            std::vector<std::string>{"resetFaults"});
  EXPECT_NE(device.getFaults().find("1 knee: overload"), std::string::npos);

  // Commanded on, it is not sent the goal, and its fault stays.
  knee->command(kPi / 2);
  hip->command(kPi / 2);
  ASSERT_TRUE(eventually([&] { return goal(2) == 3072; }));
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  EXPECT_EQ(goal(1), 2048);
  EXPECT_EQ(device.servos->fault(1), PhStsError::Load);
  auto sensor = device.find<PhJointStateSensor>("Joints");
  EXPECT_EQ(sensor->latest()->joints[0].fault, PhStsError::Load);

  // Still so after the bus is opened again.
  device.servos->setUnplugged(true);
  ASSERT_TRUE(eventually([&] { return !device.isStreaming(); }));
  device.servos->setUnplugged(false);
  ASSERT_TRUE(eventually([&] { return device.isStreaming(); }));
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  EXPECT_EQ(goal(1), 2048);

  // Reset, and commanded again (opening the bus forgot every target).
  EXPECT_TRUE(device.resetFaults());
  knee->command(kPi / 2);
  ASSERT_TRUE(eventually([&] { return goal(1) == 3072; }));
  EXPECT_TRUE(eventually([&] { return device.getFaults().empty(); }));
  EXPECT_EQ(device.servos->fault(1), 0) << "the goal cleared it";
  device.disable();
}

// One packet carries a position servo's torque, acceleration and goal; the
// torque limit and the list's gains are set as the bus opens.
TEST(PhFeetechBusResource, GoalsGoInOnePacketAndTheServosAreSetUp) {
  VirtualBusResource device;
  device.servos->add(3);
  device.setPort("virtual");
  device.setServos("3 calf p=40 i=2\n");
  device.setTorqueLimit(0.5f);
  device.setAcceleration(20);
  device.enable();
  ASSERT_TRUE(eventually([&] { return device.isStreaming(); }));
  EXPECT_EQ(device.servos->reg16(3, PhStsRegister::TorqueLimit), 500);
  EXPECT_EQ(device.servos->reg(3, PhStsRegister::PGain), 40);
  EXPECT_EQ(device.servos->reg(3, PhStsRegister::IGain), 2);
  EXPECT_EQ(device.servos->reg(3, PhStsRegister::DGain), 0) << "not listed";
  EXPECT_EQ(device.servos->reg(3, PhStsRegister::Lock), 1);

  device.findActuator("calf")->command(-kPi / 2);
  ASSERT_TRUE(eventually([&] {
    return device.servos->reg16(3, PhStsRegister::PresentPosition) == 1024;
  }));
  EXPECT_EQ(device.servos->reg(3, PhStsRegister::TorqueEnable), 1);
  EXPECT_EQ(device.servos->reg(3, PhStsRegister::Acceleration), 20);
  EXPECT_GT(device.servos->syncWrites(PhStsRegister::TorqueEnable), 0);
  EXPECT_EQ(device.servos->syncWrites(PhStsRegister::GoalPosition), 0);
  device.disable();
}

// A gripper squeezing at the bus's gentle limit lets a ball slip; at its own
// higher one, a factory overload threshold below it would give way partway.
TEST(PhFeetechBusResource, AServoCanBeGivenMoreTorqueThanTheBus) {
  VirtualBusResource device;
  device.servos->add(3);
  device.servos->add(4);
  device.setPort("virtual");
  device.setServos("3 elbow\n4 gripper torque=1\n");
  device.setTorqueLimit(0.7f);
  device.enable();
  ASSERT_TRUE(eventually([&] { return device.isStreaming(); }));
  EXPECT_EQ(device.servos->reg16(3, PhStsRegister::TorqueLimit), 700);
  EXPECT_EQ(device.servos->reg(3, PhStsRegister::OverloadTorque), 80);
  EXPECT_EQ(device.servos->reg16(4, PhStsRegister::TorqueLimit), 1000);
  EXPECT_EQ(device.servos->reg(4, PhStsRegister::OverloadTorque), 100);
  EXPECT_EQ(device.servos->reg(4, PhStsRegister::Lock), 1);
  device.disable();
}

// A supervisor damping the robot lets go: the servo goes limp, and the next
// command takes it again.
TEST(PhFeetechBusResource, AReleasedServoGoesLimp) {
  VirtualBusResource device;
  device.servos->add(1);
  device.setPort("virtual");
  device.setServos("1 knee\n");
  device.enable();
  ASSERT_TRUE(eventually([&] { return device.isStreaming(); }));
  auto knee = device.findActuator("knee");
  const auto torque = [&] {
    return device.servos->reg(1, PhStsRegister::TorqueEnable);
  };
  knee->command(0.5f);
  ASSERT_TRUE(eventually([&] { return torque() == 1; }));
  EXPECT_TRUE(device.releaseActuator("knee"));
  ASSERT_TRUE(eventually([&] { return torque() == 0; }));
  knee->command(0.5f);
  EXPECT_TRUE(eventually([&] { return torque() == 1; }));
  device.disable();
}

// ── Hardware ─────────────────────────────────────────────────────────────

// LeKiwi's three wheel servos (ids 7-9) on a real bus, when PH_FEETECH_PORT
// names it -- otherwise skipped. They turn: lift the robot off the ground.
//
//   set PH_FEETECH_PORT=COM4
//   PhantomFeetechTest --gtest_filter=PhFeetechHardware.*
TEST(PhFeetechHardware, WheelsTurnAtTheCommandedSpeedAndStop) {
  const char *port = std::getenv("PH_FEETECH_PORT");
  if (!port)
    GTEST_SKIP() << "PH_FEETECH_PORT names no bus";
  PhFeetechBusResource device;
  device.setPort(port);
  device.setServos("7 base_left_wheel velocity\n"
                   "8 base_back_wheel velocity\n"
                   "9 base_right_wheel velocity\n");
  device.enable();
  ASSERT_TRUE(eventually([&] { return device.isStreaming(); }))
      << device.getStatus().message;
  const auto wheels = device.getActuators();
  ASSERT_EQ(wheels.size(), 3u);

  const auto turnAt = [&](float speed) {
    for (int i = 0; i < 20; ++i) {
      for (const auto &wheel : wheels)
        wheel->command(speed);
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    std::printf("  commanded %+.2f rad/s:", speed);
    for (const auto &wheel : wheels) {
      std::printf("  %s %+.3f", wheel->name().c_str(), wheel->feedback());
      EXPECT_NEAR(wheel->feedback(), speed, 0.2f + std::abs(speed) * 0.2f)
          << wheel->name();
    }
    std::printf("\n  %s\n", device.getStatus().message.c_str());
  };
  turnAt(1.0f);
  turnAt(-1.0f);
  turnAt(0.0f);

  device.disable();
  EXPECT_FALSE(device.isStreaming());
}

TEST(PhFeetechBusResource, CaptureZeroCentresTheServosWhereTheyAre) {
  VirtualBusResource device;
  device.servos->add(1, 1800);
  // Near the seam: a zero kept as 4000 would wrap a goal of +0.5 rad past
  // 4095 and drive the servo the long way round.
  device.servos->add(2, 4000);
  device.servos->add(7, 100);
  device.setPort("virtual");
  device.setServos("1 shoulder  # arm\n2 elbow zero=1000\n7 wheel velocity\n");
  EXPECT_FALSE(device.captureZero()) << "not running";
  device.enable();
  auto shoulder = device.findActuator("shoulder");
  ASSERT_TRUE(eventually([&] { return shoulder->hasFeedback(); }));
  shoulder->command(0.2f);
  ASSERT_TRUE(eventually(
      [&] { return device.servos->reg(1, PhStsRegister::TorqueEnable) == 1; }));
  const int shoulderAt =
      device.servos->reg16(1, PhStsRegister::PresentPosition);
  device.servos->setLateOffsetAnswers(true);
  ASSERT_TRUE(device.captureZero());
  EXPECT_EQ(device.getServos(), "1 shoulder zero=2048  # arm\n2 elbow "
                                "zero=2048\n7 wheel velocity\n");
  // The servos read the middle there, written locked, and went limp.
  for (const uint8_t id : {1, 2}) {
    EXPECT_EQ(device.servos->reg16(id, PhStsRegister::PresentPosition), 2048)
        << int(id);
    EXPECT_EQ(device.servos->reg(id, PhStsRegister::Lock), 1) << int(id);
  }
  EXPECT_EQ(phStsDecodeSigned(
                device.servos->reg16(1, PhStsRegister::HomingOffset), 11),
            shoulderAt - 2048);
  EXPECT_EQ(phStsDecodeSigned(
                device.servos->reg16(2, PhStsRegister::HomingOffset), 11),
            4000 - 2048);
  shoulder = device.findActuator("shoulder");
  ASSERT_TRUE(eventually([&] {
    return shoulder->hasFeedback() && std::abs(shoulder->feedback()) < 1e-4f;
  }));
  EXPECT_EQ(device.servos->reg(1, PhStsRegister::TorqueEnable), 0)
      << "limp until commanded again";

  // Commanded in the new frame once the bus is open on it (the elbow reads
  // 0 only with its new zero): a goal past where the old one wrapped.
  auto elbow = device.findActuator("elbow");
  ASSERT_TRUE(eventually([&] {
    elbow = device.findActuator("elbow");
    return elbow->hasFeedback() && std::abs(elbow->feedback()) < 1e-4f;
  }));
  elbow->command(0.5f);
  const long wanted =
      2048 + std::lround(0.5f * 4096 / (2 * std::numbers::pi_v<float>));
  EXPECT_TRUE(eventually([&] {
    return device.servos->reg16(2, PhStsRegister::GoalPosition) == wanted;
  }));
  device.disable();
}
