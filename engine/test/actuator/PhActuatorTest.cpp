#include "device/actuator/PhActuator.hpp"

#include "core/PhTensor.hpp"
#include "device/actuator/PhActuatorGlyph.hpp"
#include "device/pin/PhPinAccess.hpp"
#include "device/pin/PhPinHandles.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "reflection/PhVariant.hpp"
#include "resource/device/PhPinActuatorResource.hpp"
#include "resource/device/PhPinHeaderResource.hpp"
#include "scene/3d/components/PhSensorComponent3d.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/nodes/device/PhActuatorArrayNode.hpp"
#include "scene/graph/nodes/device/PhActuatorNode.hpp"
#include "scene/graph/nodes/device/PhOmniBaseNode.hpp"
#include "scene/graph/nodes/math/PhSplitVec2Node.hpp"

#include <chrono>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <numbers>
#include <thread>

#include <gtest/gtest.h>

namespace {

constexpr float kPi = std::numbers::pi_v<float>;

// A pin header that records what is put out on it: GPIO levels, PWM duties,
// and whether a channel is open. PWM on 12, 13, 18, 19, as on a Pi.
class RecordingHeader : public PhPinHeaderResource {
public:
  struct State {
    std::mutex mutex;
    std::map<int, bool> gpio;
    std::map<int, float> duty;
    std::map<int, int> frequency;
  };
  std::shared_ptr<State> state = std::make_shared<State>();

  ~RecordingHeader() override { closePins(); }

  bool level(int pin) {
    std::lock_guard<std::mutex> lock(state->mutex);
    return state->gpio[pin];
  }
  float duty(int pin) {
    std::lock_guard<std::mutex> lock(state->mutex);
    return state->duty[pin];
  }
  int frequency(int pin) {
    std::lock_guard<std::mutex> lock(state->mutex);
    return state->frequency[pin];
  }
  std::shared_ptr<PhPinAccess> pins() { return findService<PhPinAccess>(); }

protected:
  static bool isPwm(int pin) {
    return pin == 12 || pin == 13 || pin == 18 || pin == 19;
  }

  std::vector<PhPinInfo> pinMap() const override {
    std::vector<PhPinInfo> pins;
    for (int n = 0; n <= 27; ++n) {
      PhPinInfo pin;
      pin.number = n;
      pin.label = "GPIO" + std::to_string(n);
      pin.supportsPwm = isPwm(n);
      pins.push_back(pin);
    }
    return pins;
  }

  std::unique_ptr<PhGpioLine> openGpio(int pin,
                                       const PhGpioConfig &config) override {
    std::lock_guard<std::mutex> lock(state->mutex);
    state->gpio[pin] = config.initialLevel;
    return std::make_unique<Line>(state, pin);
  }

  std::unique_ptr<PhPwmChannel> openPwm(int pin,
                                        const PhPwmConfig &config) override {
    if (!isPwm(pin))
      return nullptr;
    std::lock_guard<std::mutex> lock(state->mutex);
    state->duty[pin] = config.duty;
    state->frequency[pin] = config.frequencyHz;
    return std::make_unique<Pwm>(state, pin);
  }

private:
  class Line : public PhGpioLine {
  public:
    Line(std::shared_ptr<State> state, int pin)
        : _state(std::move(state)), _pin(pin) {}
    bool write(bool level) override {
      std::lock_guard<std::mutex> lock(_state->mutex);
      _state->gpio[_pin] = level;
      return true;
    }
    bool read(bool &level) override {
      std::lock_guard<std::mutex> lock(_state->mutex);
      level = _state->gpio[_pin];
      return true;
    }

  private:
    std::shared_ptr<State> _state;
    int _pin;
  };

  class Pwm : public PhPwmChannel {
  public:
    Pwm(std::shared_ptr<State> state, int pin)
        : _state(std::move(state)), _pin(pin) {}
    bool setDuty(float duty) override {
      std::lock_guard<std::mutex> lock(_state->mutex);
      _state->duty[_pin] = duty;
      return true;
    }
    bool setFrequency(int hz) override {
      std::lock_guard<std::mutex> lock(_state->mutex);
      _state->frequency[_pin] = hz;
      return true;
    }
    bool enable(bool) override { return true; }

  private:
    std::shared_ptr<State> _state;
    int _pin;
  };
};

std::shared_ptr<PhSensorSourceResource>
asDevice(const std::shared_ptr<PhSensorSourceResource> &device) {
  return device;
}

// A servo on pin 18 of `header`, at the common 500..2500 us over -90..90.
std::shared_ptr<PhServoResource>
servoOn(const std::shared_ptr<RecordingHeader> &header, int pin = 18) {
  auto servo = std::make_shared<PhServoResource>();
  servo->setHeader(asDevice(header));
  servo->setPin(pin);
  return servo;
}

// Duty of a pulse `micros` long at 50 Hz.
float dutyOf(float micros) { return micros * 1e-6f * 50.0f; }

// One robot as a policy sees it: a device with an actuator per joint. The
// shoulder reports where it got to (halfway, to tell it from the command);
// the gripper and the wheel do not.
class TestArm : public PhSensorSourceResource {
public:
  std::shared_ptr<PhActuator> shoulder = std::make_shared<PhActuator>(
      PhActuatorType::Position, "shoulder", PhActuatorRange{-kPi / 2, kPi / 2});
  std::shared_ptr<PhActuator> gripper =
      std::make_shared<PhActuator>(PhActuatorType::Level, "gripper");
  std::shared_ptr<PhActuator> wheel =
      std::make_shared<PhActuator>(PhActuatorType::Velocity, "wheel");

  TestArm() {
    shoulder->setHandler(
        [this](float target) { shoulder->setFeedback(target * 0.5f); });
    setActuators({shoulder, gripper, wheel});
  }
};

std::shared_ptr<PhTensor> tensorOf(std::vector<float> values) {
  return PhTensor::fromFloats({static_cast<int64_t>(values.size())},
                              values.data());
}

std::vector<float> valuesOf(const PhVariant &value) {
  auto tensor = value.getAs<PhTensor>();
  if (!tensor || !tensor->floatData())
    return {};
  return std::vector<float>(tensor->floatData(),
                            tensor->floatData() + tensor->elementCount());
}

void expectNear(const PhVector3f &actual, const PhVector3f &expected) {
  EXPECT_NEAR(actual.x(), expected.x(), 1e-5f);
  EXPECT_NEAR(actual.y(), expected.y(), 1e-5f);
  EXPECT_NEAR(actual.z(), expected.z(), 1e-5f);
}

} // namespace

// ── The actuator ─────────────────────────────────────────────────────────

TEST(PhActuator, ClampsWhatItIsToldByItsKindAndRange) {
  PhActuator position(PhActuatorType::Position, "Joint", {-1.0f, 1.0f});
  EXPECT_FALSE(position.hasTarget());
  EXPECT_FLOAT_EQ(position.command(0.5f), 0.5f);
  EXPECT_FLOAT_EQ(position.command(3.0f), 1.0f);
  EXPECT_FLOAT_EQ(position.target(), 1.0f);
  EXPECT_EQ(position.commandCount(), 2u);

  PhActuator level(PhActuatorType::Level, "Dimmer");
  EXPECT_FLOAT_EQ(level.command(1.5f), 1.0f);
  EXPECT_FLOAT_EQ(level.command(-0.2f), 0.0f);

  PhActuator relay(PhActuatorType::Switch, "Relay");
  EXPECT_FLOAT_EQ(relay.command(0.7f), 1.0f);
  EXPECT_FLOAT_EQ(relay.command(0.2f), 0.0f);

  PhActuator wheel(PhActuatorType::Velocity, "Wheel"); // no range: as told
  EXPECT_FLOAT_EQ(wheel.command(-42.0f), -42.0f);
}

// A policy that diverged must not throw an arm across the room.
// Let go: no target, a driver sees released() until the next command.
TEST(PhActuator, AReleaseForgetsTheTargetUntilTheNextCommand) {
  PhActuator servo(PhActuatorType::Position, "Servo");
  servo.command(0.5f);
  const uint64_t before = servo.commandCount();
  servo.release();
  EXPECT_FALSE(servo.hasTarget());
  EXPECT_TRUE(servo.released());
  EXPECT_GT(servo.commandCount(), before);
  servo.command(0.25f);
  EXPECT_FALSE(servo.released());
  EXPECT_FLOAT_EQ(servo.target(), 0.25f);
}

TEST(PhActuator, RefusesNaN) {
  PhActuator joint(PhActuatorType::Position, "Joint");
  int applied = 0;
  joint.setHandler([&](float) { ++applied; });
  joint.command(0.25f);
  EXPECT_FLOAT_EQ(joint.command(std::numeric_limits<float>::quiet_NaN()),
                  0.25f);
  EXPECT_FLOAT_EQ(joint.target(), 0.25f);
  EXPECT_EQ(applied, 1);
  EXPECT_EQ(joint.commandCount(), 1u);
}

TEST(PhActuator, HandsTheDriverWhatWasStored) {
  PhActuator joint(PhActuatorType::Position, "Joint", {0.0f, 1.0f});
  float applied = -1.0f;
  joint.setHandler([&](float target) { applied = target; });
  joint.command(2.0f);
  EXPECT_FLOAT_EQ(applied, 1.0f); // clamped before the driver sees it

  joint.setFeedback(0.8f);
  EXPECT_TRUE(joint.hasFeedback());
  EXPECT_FLOAT_EQ(joint.feedback(), 0.8f);

  joint.reset(); // the device stopped
  EXPECT_FALSE(joint.hasTarget());
  EXPECT_FALSE(joint.hasFeedback());
}

// A wheel's feedback is its speed; where it has got to comes separately.
TEST(PhActuator, AWheelSaysWhereItIsBesidesHowFast) {
  PhActuator wheel(PhActuatorType::Velocity, "Wheel");
  EXPECT_FALSE(wheel.hasPosition());
  wheel.setFeedback(1.5f);
  wheel.setPosition(12.0f); // past a turn: counted on
  EXPECT_FLOAT_EQ(wheel.feedback(), 1.5f);
  ASSERT_TRUE(wheel.hasPosition());
  EXPECT_FLOAT_EQ(wheel.position(), 12.0f);
  wheel.reset();
  EXPECT_FALSE(wheel.hasPosition());
}

// For a script or the MCP tools, which hold no actuator: by name.
TEST(PhActuator, ADeviceCommandsOneByName) {
  PhServoResource servo;
  const std::string name = servo.actuator()->name();
  EXPECT_TRUE(servo.commandActuator(name, 0.1f));
  EXPECT_FLOAT_EQ(servo.actuator()->target(), 0.1f);
  EXPECT_FALSE(servo.commandActuator("nothing", 0.1f));
  EXPECT_FALSE(servo.commandActuator("", 0.1f));
}

// ── On a device ──────────────────────────────────────────────────────────

TEST(PhPinActuators, AreDevicesWithOneActuator) {
  PhServoResource servo;
  ASSERT_TRUE(servo.findActuator());
  EXPECT_EQ(servo.findActuator("Servo"), servo.findActuator());
  EXPECT_EQ(servo.getActuatorListStr(), "Servo");
  EXPECT_EQ(servo.getActuatorNames(),
            std::vector<std::string>{"Position/Servo"});
  EXPECT_EQ(servo.findActuator("Nope"), nullptr);

  PhDigitalOutputResource relay;
  EXPECT_EQ(relay.findActuator()->type(), PhActuatorType::Switch);
  PhPwmOutputResource dimmer;
  EXPECT_EQ(dimmer.findActuator()->type(), PhActuatorType::Level);

  // What New Asset offers: the three kinds, not their base.
  EXPECT_EQ(PhTypeRegistry::getTypeByName("PinActuatorResource")
                ->getConstructorCount(),
            0u);
  for (const char *name :
       {"ServoResource", "PwmOutputResource", "DigitalOutputResource"}) {
    PhTypeInfo *type = PhTypeRegistry::getTypeByName(name);
    ASSERT_NE(type, nullptr) << name;
    EXPECT_EQ(type->getConstructorCount(), 1u) << name;
  }
}

TEST(PhServoResource, OffersOnlyThePwmPinsOfItsHeader) {
  auto header = std::make_shared<RecordingHeader>();
  PhServoResource servo;
  EXPECT_EQ(servo.getPinListStr(), "");
  servo.setHeader(asDevice(header));
  EXPECT_EQ(servo.getPinListStr(),
            "12\tGPIO12\n13\tGPIO13\n18\tGPIO18\n19\tGPIO19");

  PhDigitalOutputResource relay;
  relay.setHeader(asDevice(header));
  EXPECT_NE(relay.getPinListStr().find("17\tGPIO17"), std::string::npos);
}

TEST(PhServoResource, TurnsAnAngleIntoAPulse) {
  auto header = std::make_shared<RecordingHeader>();
  auto servo = servoOn(header);
  auto actuator = servo->findActuator();
  EXPECT_FLOAT_EQ(actuator->range().min, -kPi / 2);
  EXPECT_FLOAT_EQ(actuator->range().max, kPi / 2);

  servo->enable();
  EXPECT_TRUE(header->isStreaming()); // the header is in use with it
  EXPECT_TRUE(servo->isStreaming());
  EXPECT_TRUE(header->pins()->isPwmAcquired(18));
  EXPECT_EQ(header->frequency(18), 50);
  // Nothing until told: a servo must not jump somewhere when its graph loads.
  EXPECT_FLOAT_EQ(header->duty(18), 0.0f);

  actuator->command(0.0f);
  EXPECT_NEAR(header->duty(18), dutyOf(1500.0f), 1e-6f);
  actuator->command(kPi / 2);
  EXPECT_NEAR(header->duty(18), dutyOf(2500.0f), 1e-6f);
  actuator->command(-kPi); // past the end: held at the end
  EXPECT_NEAR(header->duty(18), dutyOf(500.0f), 1e-6f);

  // A narrower pulse range moves the standing command at once.
  servo->setMinPulse(1000.0f);
  EXPECT_NEAR(header->duty(18), dutyOf(1000.0f), 1e-6f);

  // Let go: limp, and the pin free.
  servo->disable();
  EXPECT_FLOAT_EQ(header->duty(18), 0.0f);
  EXPECT_FALSE(header->pins()->isPwmAcquired(18));
  EXPECT_FALSE(actuator->hasTarget());
  EXPECT_FALSE(header->isStreaming());
}

TEST(PhServoResource, APinWithoutPwmIsRefused) {
  auto header = std::make_shared<RecordingHeader>();
  auto servo = servoOn(header, 17);
  servo->enable();
  EXPECT_FALSE(servo->isStreaming());
  servo->findActuator()->command(0.0f); // nowhere to go: harmless

  servo->setPin(13); // rewired while in use
  EXPECT_TRUE(servo->isStreaming());
  EXPECT_NEAR(header->duty(13), dutyOf(1500.0f), 1e-6f); // the standing command
  servo->disable();
}

TEST(PhServoResource, MovesToAnotherHeaderWhileInUse) {
  auto a = std::make_shared<RecordingHeader>();
  auto b = std::make_shared<RecordingHeader>();
  auto servo = servoOn(a);
  servo->enable();
  servo->findActuator()->command(0.0f);
  ASSERT_TRUE(a->pins()->isPwmAcquired(18));

  servo->setHeader(asDevice(b));
  EXPECT_FALSE(a->isStreaming()); // the claim moved with it
  EXPECT_FALSE(a->pins()->isPwmAcquired(18));
  EXPECT_TRUE(b->pins()->isPwmAcquired(18));
  EXPECT_NEAR(b->duty(18), dutyOf(1500.0f), 1e-6f);
  servo->disable();
}

TEST(PhPwmOutputResource, PutsTheLevelOutAsDuty) {
  auto header = std::make_shared<RecordingHeader>();
  auto dimmer = std::make_shared<PhPwmOutputResource>();
  dimmer->setHeader(asDevice(header));
  dimmer->setPin(12);
  dimmer->enable();
  EXPECT_EQ(header->frequency(12), 1000);

  dimmer->findActuator()->command(0.3f);
  EXPECT_FLOAT_EQ(header->duty(12), 0.3f);
  dimmer->setFrequency(200); // reclaimed at the new rate, still at 0.3
  EXPECT_EQ(header->frequency(12), 200);
  EXPECT_FLOAT_EQ(header->duty(12), 0.3f);

  dimmer->disable();
  EXPECT_FLOAT_EQ(header->duty(12), 0.0f);
  EXPECT_FALSE(header->pins()->isPwmAcquired(12));
}

TEST(PhDigitalOutputResource, SwitchesTheLine) {
  auto header = std::make_shared<RecordingHeader>();
  auto relay = std::make_shared<PhDigitalOutputResource>();
  relay->setHeader(asDevice(header));
  relay->setPin(17);
  relay->enable();
  auto output = relay->findActuator();

  output->command(1.0f);
  EXPECT_TRUE(header->level(17));
  output->command(0.0f);
  EXPECT_FALSE(header->level(17));

  // Active low: on pulls the line down, and off -- including the resting
  // level it is claimed at -- leaves it high.
  relay->setActiveLow(true);
  EXPECT_TRUE(header->level(17)); // reclaimed, still off
  output->command(1.0f);
  EXPECT_FALSE(header->level(17));

  relay->disable();
  EXPECT_TRUE(header->level(17)); // off
  EXPECT_FALSE(header->pins()->isGpioAcquired(17));
}

// ── The node ─────────────────────────────────────────────────────────────

TEST(PhActuatorNode, CommandsTheActuatorWhileLoaded) {
  auto header = std::make_shared<RecordingHeader>();
  auto servo = servoOn(header);
  auto actuator = servo->findActuator();

  PhActuatorNode node;
  node.setDevice(asDevice(servo));
  EXPECT_EQ(node.getActuatorListStr(), "Servo");
  node.sceneLoad();
  EXPECT_TRUE(servo->isStreaming());
  node.sceneStart();

  node.getInputs()[0]->setValue(PhVariant(kPi / 2));
  node.process();
  EXPECT_NEAR(header->duty(18), dutyOf(2500.0f), 1e-6f);
  EXPECT_FLOAT_EQ(node.getOutputs()[0]->value().toFloat(), kPi / 2);
  EXPECT_FALSE(node.getOutputs()[2]->value().toBool()); // a hobby servo
  EXPECT_FALSE(node.getOutputs()[1]->value().isValid());

  // Held, not resent: the device keeps the last command.
  node.process();
  node.process();
  EXPECT_EQ(actuator->commandCount(), 1u);

  node.getInputs()[0]->setValue(PhVariant(10.0f)); // past the end
  node.process();
  EXPECT_EQ(actuator->commandCount(), 2u);
  EXPECT_FLOAT_EQ(node.getOutputs()[0]->value().toFloat(), kPi / 2);

  // Unloading the graph stops what it was driving.
  node.sceneStop();
  node.sceneUnload();
  EXPECT_FLOAT_EQ(header->duty(18), 0.0f);
  EXPECT_FALSE(servo->isStreaming());
}

TEST(PhActuatorNode, ReportsFeedbackWhenTheDeviceHasIt) {
  // A device that measures where it got to, as a smart servo does.
  class SmartServo : public PhSensorSourceResource {
  public:
    std::shared_ptr<PhActuator> joint =
        std::make_shared<PhActuator>(PhActuatorType::Position, "Joint");
    SmartServo() {
      joint->setHandler([this](float target) {
        joint->setFeedback(target * 0.5f); // halfway there
      });
      setActuators({joint});
    }
  };
  auto device = std::make_shared<SmartServo>();
  PhActuatorNode node;
  node.setDevice(asDevice(device));
  node.sceneLoad();
  node.getInputs()[0]->setValue(PhVariant(1.0f));
  node.process();
  EXPECT_TRUE(node.getOutputs()[2]->value().toBool());
  EXPECT_FLOAT_EQ(node.getOutputs()[1]->value().toFloat(), 0.5f);
  node.sceneUnload();
}

// ── In the 3D view ───────────────────────────────────────────────────────

// A servo is its travel as an arc, and a needle where it was told to go --
// in its own frame, 0 along +x and +90 degrees along +y.
TEST(PhActuatorGlyph, AServoIsAnArcAndANeedle) {
  PhActuator servo(PhActuatorType::Position, "Servo",
                   PhActuatorRange{-kPi / 2, kPi / 2});
  PhActuatorGlyph glyph = phActuatorGlyph(servo, 1.0f);
  ASSERT_EQ(glyph.paths.size(), 1u); // nothing told yet: the travel alone
  const auto &travel = glyph.paths[0];
  EXPECT_EQ(travel.role, PhActuatorGlyph::Role::Travel);
  EXPECT_FALSE(travel.closed);
  expectNear(travel.points.front(), PhVector3f(0, -1, 0));
  expectNear(travel.points.back(), PhVector3f(0, 1, 0));
  EXPECT_TRUE(glyph.markers.empty());

  servo.command(kPi / 2);
  glyph = phActuatorGlyph(servo, 1.0f);
  ASSERT_EQ(glyph.paths.size(), 2u);
  EXPECT_EQ(glyph.paths[1].role, PhActuatorGlyph::Role::Target);
  ASSERT_EQ(glyph.markers.size(), 1u);
  expectNear(glyph.markers[0].position, PhVector3f(0, 1.15f, 0));

  servo.setFeedback(0.0f); // still at the start
  glyph = phActuatorGlyph(servo, 1.0f);
  ASSERT_EQ(glyph.markers.size(), 2u);
  EXPECT_EQ(glyph.markers[1].role, PhActuatorGlyph::Role::Feedback);
  expectNear(glyph.markers[1].position, PhVector3f(0.9f, 0, 0));
}

TEST(PhActuatorGlyph, ASlideIsItsStrokeAlongZ) {
  PhActuator slide(PhActuatorType::Position, "Slide",
                   PhActuatorRange{0.0f, 0.2f});
  slide.setMotion(PhActuatorMotion::Linear);
  slide.command(0.05f);
  const PhActuatorGlyph glyph = phActuatorGlyph(slide, 0.1f);
  expectNear(glyph.paths[0].points.front(), PhVector3f(0, 0, 0));
  expectNear(glyph.paths[0].points.back(), PhVector3f(0, 0, 0.2f));
  ASSERT_EQ(glyph.markers.size(), 1u);
  expectNear(glyph.markers[0].position, PhVector3f(0, 0, 0.05f)); // metres
}

// A speed sweeps an arc as far round as it is fast, the way it turns.
TEST(PhActuatorGlyph, ASpeedSweepsItsWay) {
  PhActuator wheel(PhActuatorType::Velocity, "Wheel",
                   PhActuatorRange{-10.0f, 10.0f});
  wheel.command(-5.0f); // half speed, backwards
  const PhActuatorGlyph glyph = phActuatorGlyph(wheel, 1.0f);
  ASSERT_EQ(glyph.markers.size(), 1u);
  const float sweep = -0.5f * 1.5f * kPi;
  expectNear(glyph.markers[0].position,
             PhVector3f(std::cos(sweep), std::sin(sweep), 0));
}

TEST(PhActuatorGlyph, ALevelFillsItsBarAndASwitchLightsUp) {
  PhActuator dimmer(PhActuatorType::Level, "Dimmer");
  dimmer.command(0.25f);
  PhActuatorGlyph glyph = phActuatorGlyph(dimmer, 1.0f);
  EXPECT_TRUE(glyph.paths[0].closed); // the bar's frame
  expectNear(glyph.markers[0].position, PhVector3f(0, 0, 0.25f));

  PhActuator relay(PhActuatorType::Switch, "Relay");
  EXPECT_FALSE(phActuatorGlyph(relay, 1.0f).on);
  relay.command(1.0f);
  glyph = phActuatorGlyph(relay, 1.0f);
  EXPECT_TRUE(glyph.on);
  EXPECT_EQ(glyph.paths.size(), 2u);
}

TEST(PhSensorComponent3d, ShowsADevicesActuators) {
  PhTypeInfo *type = PhTypeRegistry::getTypeByName("SensorComponent3d");
  ASSERT_NE(type, nullptr);
  EXPECT_NE(type->getProperty("showActuators"), nullptr);
  EXPECT_NE(type->getProperty("actuatorSize"), nullptr);

  PhSensorComponent3d component;
  EXPECT_TRUE(component.getShowActuators());
  component.setActuatorSize(0.0f);
  EXPECT_GT(component.getActuatorSize(), 0.0f); // never collapses to nothing
}

// ── Many at once, as a tensor ────────────────────────────────────────────

TEST(PhActuatorArrayNode, CommandsEachActuatorFromItsElement) {
  auto arm = std::make_shared<TestArm>();
  PhActuatorArrayNode node;
  node.setDevice(asDevice(arm));
  node.sceneLoad();
  node.sceneStart();

  node.getInputs()[0]->setValue(PhVariant(tensorOf({0.5f, 0.3f, -2.0f})));
  node.process();
  EXPECT_EQ(node.count(), 3);
  EXPECT_FLOAT_EQ(arm->shoulder->target(), 0.5f);
  EXPECT_FLOAT_EQ(arm->gripper->target(), 0.3f);
  EXPECT_FLOAT_EQ(arm->wheel->target(), -2.0f);

  EXPECT_EQ(valuesOf(node.getOutputs()[0]->value()),
            (std::vector<float>{0.5f, 0.3f, -2.0f}));
  EXPECT_EQ(valuesOf(node.getOutputs()[1]->value()),
            (std::vector<float>{0.25f, 0.0f, 0.0f}));
  EXPECT_EQ(valuesOf(node.getOutputs()[2]->value()),
            (std::vector<float>{1.0f, 0.0f, 0.0f}));

  // A policy that holds an output still does not re-command it.
  node.process();
  EXPECT_EQ(arm->shoulder->commandCount(), 1u);
  node.getInputs()[0]->setValue(PhVariant(tensorOf({0.5f, 0.6f, -2.0f})));
  node.process();
  EXPECT_EQ(arm->shoulder->commandCount(), 1u);
  EXPECT_EQ(arm->gripper->commandCount(), 2u);

  node.sceneStop();
  node.sceneUnload();
}

// So that a driver can tell a held speed from a commander that stopped. At
// rest there is nothing to keep going.
TEST(PhActuatorArrayNode, AWheelAtSpeedIsToldAgainEveryFrame) {
  auto arm = std::make_shared<TestArm>();
  PhActuatorArrayNode node;
  node.setDevice(asDevice(arm));
  node.sceneLoad();
  node.sceneStart();

  node.getInputs()[0]->setValue(PhVariant(tensorOf({0.5f, 0.3f, -2.0f})));
  node.process();
  node.process();
  node.process();
  EXPECT_EQ(arm->wheel->commandCount(), 3u);
  EXPECT_EQ(arm->shoulder->commandCount(), 1u);

  node.getInputs()[0]->setValue(PhVariant(tensorOf({0.5f, 0.3f, 0.0f})));
  node.process();
  node.process();
  EXPECT_EQ(arm->wheel->commandCount(), 4u);

  node.sceneStop();
  node.sceneUnload();
}

TEST(PhActuatorArrayNode, NamesPickAndOrderTheActuators) {
  auto arm = std::make_shared<TestArm>();
  PhActuatorArrayNode node;
  node.setDevice(asDevice(arm));
  // Out of order, a name the arm does not have, and spaces.
  node.setActuators("wheel, elbow ,shoulder");
  node.sceneLoad();

  node.getInputs()[0]->setValue(PhVariant(tensorOf({1.0f, 9.0f, -0.5f})));
  node.process();
  EXPECT_EQ(node.count(), 3);
  EXPECT_FLOAT_EQ(arm->wheel->target(), 1.0f);
  EXPECT_FLOAT_EQ(arm->shoulder->target(), -0.5f); // after the missing one
  EXPECT_FALSE(arm->gripper->hasTarget());         // not named, not touched
  EXPECT_EQ(valuesOf(node.getOutputs()[0]->value()),
            (std::vector<float>{1.0f, 0.0f, -0.5f}));
  node.sceneUnload();
}

// What a policy trained on [-1, 1] actions speaks, both ways.
TEST(PhActuatorArrayNode, SpeaksTheNormalizedRangeOfAPolicy) {
  auto arm = std::make_shared<TestArm>();
  PhActuatorArrayNode node;
  node.setDevice(asDevice(arm));
  node.setNormalized(true);
  node.sceneLoad();

  node.getInputs()[0]->setValue(PhVariant(tensorOf({1.0f, -1.0f, 3.0f})));
  node.process();
  EXPECT_FLOAT_EQ(arm->shoulder->target(), kPi / 2); // +1: the range's end
  EXPECT_FLOAT_EQ(arm->gripper->target(), 0.0f);     // -1: a level's 0
  EXPECT_FLOAT_EQ(arm->wheel->target(), 3.0f);       // no range: as it is

  const std::vector<float> target = valuesOf(node.getOutputs()[0]->value());
  ASSERT_EQ(target.size(), 3u);
  EXPECT_NEAR(target[0], 1.0f, 1e-6f);
  EXPECT_NEAR(target[1], -1.0f, 1e-6f);
  EXPECT_NEAR(target[2], 3.0f, 1e-6f);
  // Feedback in the same terms: the shoulder got halfway, to +pi/4.
  EXPECT_NEAR(valuesOf(node.getOutputs()[1]->value())[0], 0.5f, 1e-6f);
  node.sceneUnload();
}

// A diverging policy holds still rather than lunges; a short command leaves
// the rest where they were.
TEST(PhActuatorArrayNode, ANaNOrAMissingElementMovesNothing) {
  auto arm = std::make_shared<TestArm>();
  PhActuatorArrayNode node;
  node.setDevice(asDevice(arm));
  node.sceneLoad();
  node.getInputs()[0]->setValue(PhVariant(tensorOf({0.2f, 0.2f, 0.2f})));
  node.process();

  node.getInputs()[0]->setValue(
      PhVariant(tensorOf({std::numeric_limits<float>::quiet_NaN(), 0.4f})));
  node.process();
  EXPECT_FLOAT_EQ(arm->shoulder->target(), 0.2f);
  EXPECT_FLOAT_EQ(arm->gripper->target(), 0.4f);
  EXPECT_FLOAT_EQ(arm->wheel->target(), 0.2f);
  node.sceneUnload();
}

// ── An omni-wheeled base ─────────────────────────────────────────────────

namespace {

std::vector<float> wheelsFor(PhOmniBaseNode &node, float forward, float left,
                             float turn) {
  node.getInputs()[0]->setValue(PhVariant(static_cast<double>(forward)));
  node.getInputs()[1]->setValue(PhVariant(static_cast<double>(left)));
  node.getInputs()[2]->setValue(PhVariant(static_cast<double>(turn)));
  node.process();
  return valuesOf(node.getOutputs()[0]->value());
}

void expectNear(const std::vector<float> &actual,
                const std::vector<float> &expected, float tolerance = 1e-4f) {
  ASSERT_EQ(actual.size(), expected.size());
  for (size_t i = 0; i < actual.size(); ++i)
    EXPECT_NEAR(actual[i], expected[i], tolerance) << "wheel " << i;
}

} // namespace

// LeKiwi's, as LeRobot turns a body velocity into wheel speeds: left, back
// and right at 150, -90 and 30 degrees; 5 cm wheels 12.5 cm out.
TEST(PhOmniBaseNode, TurnsHowTheBaseMovesIntoEachWheelsSpeed) {
  PhOmniBaseNode node;
  const float c = std::cos(30.0f * kPi / 180.0f) / 0.05f; // 17.32 per m/s
  // Forward: the side wheels turn against each other, the back one not.
  expectNear(wheelsFor(node, 0.1f, 0.0f, 0.0f), {-0.1f * c, 0.0f, 0.1f * c});
  // To the left: the back wheel drives it, the others half as much.
  expectNear(wheelsFor(node, 0.0f, 0.1f, 0.0f), {1.0f, -2.0f, 1.0f});
  // Turning: all alike.
  const float spin = 0.125f * 0.5f / 0.05f;
  expectNear(wheelsFor(node, 0.0f, 0.0f, 0.5f), {spin, spin, spin});
  EXPECT_FLOAT_EQ(node.getOutputs()[1]->value().toReal(), 1.0f);
}

// Asked for more than a wheel can do, the base goes slower the same way.
TEST(PhOmniBaseNode, AWheelPastItsLimitSlowsThemAllAlike) {
  PhOmniBaseNode node;
  node.setMaxWheelSpeed(4.0f);
  const auto wheels = wheelsFor(node, 1.0f, 0.0f, 0.0f); // 17.3 rad/s asked
  ASSERT_EQ(wheels.size(), 3u);
  EXPECT_NEAR(wheels[0], -4.0f, 1e-4f);
  EXPECT_NEAR(wheels[2], 4.0f, 1e-4f);
  EXPECT_NEAR(node.getOutputs()[1]->value().toReal(), 4.0f / 17.3205f, 1e-4f);
}

// 5 cm forward at 0.1 m/s: half a second of what forward is, then nothing.
TEST(PhOmniBaseNode, MovesByAsFarAsAskedAndStops) {
  PhOmniBaseNode node;
  PhOmniBaseNode plain;
  const auto expected = wheelsFor(plain, 0.1f, 0.0f, 0.0f);
  ASSERT_TRUE(node.moveBy(0.05f, 0.0f, 0.0f));
  EXPECT_TRUE(node.moving());
  node.process();
  expectNear(valuesOf(node.getOutputs()[0]->value()), expected);

  const auto began = std::chrono::steady_clock::now();
  while (node.moving() &&
         std::chrono::steady_clock::now() - began < std::chrono::seconds(2)) {
    node.process();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  const std::chrono::duration<float> took =
      std::chrono::steady_clock::now() - began;
  EXPECT_NEAR(took.count(), 0.5f, 0.1f);
  node.process();
  expectNear(valuesOf(node.getOutputs()[0]->value()), {0.0f, 0.0f, 0.0f});
}

TEST(PhOmniBaseNode, RefusesAMovePastTheLimits) {
  PhOmniBaseNode node;
  EXPECT_FALSE(node.moveBy(0.4f, 0.4f, 0.0f)); // 0.57 m together
  EXPECT_FALSE(node.moveBy(0.0f, 0.0f, 4.0f));
  EXPECT_FALSE(node.moveBy(std::nanf(""), 0.0f, 0.0f));
  EXPECT_FALSE(node.moving());
  EXPECT_TRUE(node.moveBy(0.3f, 0.4f, 0.0f));
  EXPECT_TRUE(node.moving());
  node.stopMove();
  EXPECT_FALSE(node.moving());
}

// Never faster than the base is let go: 0.25 m/s by default.
TEST(PhOmniBaseNode, AMoveKeepsToMaxSpeed) {
  PhOmniBaseNode node;
  PhOmniBaseNode plain;
  const auto expected = wheelsFor(plain, 0.25f, 0.0f, 0.0f);
  node.setMoveSpeed(5.0f);
  ASSERT_TRUE(node.moveBy(0.5f, 0.0f, 0.0f));
  node.process();
  expectNear(valuesOf(node.getOutputs()[0]->value()), expected);
}

// A hand on the stick outranks it, and it does not come back afterwards.
TEST(PhOmniBaseNode, AnInputNotAtRestEndsAMove) {
  PhOmniBaseNode node;
  node.setNormalized(true);
  ASSERT_TRUE(node.moveBy(0.5f, 0.0f, 0.0f));
  PhOmniBaseNode plain;
  const auto stick = wheelsFor(plain, 0.0f, 0.25f, 0.0f); // 1 of 0.25 m/s
  expectNear(wheelsFor(node, 0.0f, 1.0f, 0.0f), stick);
  EXPECT_FALSE(node.moving());
  expectNear(wheelsFor(node, 0.0f, 0.0f, 0.0f), {0.0f, 0.0f, 0.0f});
}

// Nobody expects the base to set off again when the graph comes back.
TEST(PhOmniBaseNode, AMoveEndsWithTheGraphAndWithAStall) {
  PhOmniBaseNode node;
  node.sceneLoad();
  node.sceneStart();
  ASSERT_TRUE(node.moveBy(0.5f, 0.0f, 0.0f));
  node.process();
  EXPECT_TRUE(node.moving());
  node.sceneStop();
  EXPECT_FALSE(node.moving());
  node.sceneStart();
  node.process();
  expectNear(valuesOf(node.getOutputs()[0]->value()), {0.0f, 0.0f, 0.0f});

  ASSERT_TRUE(node.moveBy(0.5f, 0.0f, 0.0f));
  node.process();
  EXPECT_TRUE(node.moving());
  std::this_thread::sleep_for(std::chrono::milliseconds(600));
  node.process();
  EXPECT_FALSE(node.moving());
  expectNear(valuesOf(node.getOutputs()[0]->value()), {0.0f, 0.0f, 0.0f});
  node.sceneStop();
  node.sceneUnload();
}

// The ports an Agent Tool and a Tool Result wire to: how a move came out is
// what goes back to the agent.
TEST(PhOmniBaseNode, AMoveFromTheGraphSaysHowItEnded) {
  PhOmniBaseNode node;
  node.sceneLoad();
  node.sceneStart();
  node.process();
  const auto pulses = [&](const char *output) {
    return node.findOutput(output)->value().toString();
  };
  const auto result = [&] { return pulses("moveResult"); };
  int pulse = 0;
  const auto move = [&](float forward, float turn) {
    node.findInput("moveForward")
        ->setValue(PhVariant(static_cast<double>(forward)));
    node.findInput("moveTurn")->setValue(PhVariant(static_cast<double>(turn)));
    node.findInput("move")->setValue(PhVariant(++pulse));
    node.process();
  };

  // Refused: it never starts, and says so at once.
  std::string before = pulses("moveEnded");
  move(0.6f, 0.0f);
  EXPECT_FALSE(node.moving());
  EXPECT_EQ(result().rfind("refused", 0), 0u) << result();
  EXPECT_NE(pulses("moveEnded"), before);

  // The whole way.
  move(0.02f, 0.0f);
  EXPECT_TRUE(node.moving());
  before = pulses("moveEnded");
  const auto began = std::chrono::steady_clock::now();
  while (node.moving() &&
         std::chrono::steady_clock::now() - began < std::chrono::seconds(2)) {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    node.process();
  }
  EXPECT_EQ(result(), "done");
  EXPECT_NE(pulses("moveEnded"), before);

  // A pulse already seen does not move it again.
  node.process();
  EXPECT_FALSE(node.moving());

  // Stopped from the graph.
  move(0.5f, 0.0f);
  EXPECT_TRUE(node.moving());
  node.findInput("stopMove")->setValue(PhVariant(1));
  node.process();
  EXPECT_FALSE(node.moving());
  EXPECT_EQ(result(), "stopped");
  node.sceneStop();
  node.sceneUnload();
}

// A person driving: the move ends, says who, and no new one starts until they
// have let go for a while.
TEST(PhOmniBaseNode, AHandEndsAMoveAndHoldsOffTheNext) {
  PhOmniBaseNode node;
  node.setNormalized(true);
  node.setMoveHoldoff(0.2f);
  ASSERT_TRUE(node.moveBy(0.5f, 0.0f, 0.0f));
  node.process();
  EXPECT_TRUE(node.moving());
  const std::string before = node.findOutput("interrupted")->value().toString();

  wheelsFor(node, 0.0f, 0.0f, 1.0f);
  EXPECT_FALSE(node.moving());
  EXPECT_EQ(node.findOutput("moveResult")->value().toString(),
            "interrupted: a person took the controls");
  EXPECT_NE(node.findOutput("interrupted")->value().toString(), before);

  wheelsFor(node, 0.0f, 0.0f, 0.0f); // let go
  EXPECT_FALSE(node.moveBy(0.1f, 0.0f, 0.0f));
  node.process();
  EXPECT_EQ(node.findOutput("moveResult")->value().toString(),
            "refused: a person is at the controls");
  std::this_thread::sleep_for(std::chrono::milliseconds(250));
  EXPECT_TRUE(node.moveBy(0.1f, 0.0f, 0.0f));
  EXPECT_TRUE(node.moving());
}

// Wheels whose positive is the other way: told the opposite, and what they
// report still reads as the base moving the way it was told.
TEST(PhOmniBaseNode, ReversedWheelsMoveTheBaseTheSameWay) {
  PhOmniBaseNode plain;
  const auto expected = wheelsFor(plain, 0.1f, -0.05f, 0.4f);
  PhOmniBaseNode node;
  node.setReverseWheels(true);
  const auto wheels = wheelsFor(node, 0.1f, -0.05f, 0.4f);
  ASSERT_EQ(wheels.size(), expected.size());
  for (size_t i = 0; i < wheels.size(); ++i)
    EXPECT_NEAR(wheels[i], -expected[i], 1e-4f) << "wheel " << i;

  node.getInputs()[3]->setValue(PhVariant(tensorOf(wheels)));
  node.process();
  EXPECT_NEAR(node.getOutputs()[2]->value().toReal(), 0.1f, 1e-4f);
  EXPECT_NEAR(node.getOutputs()[3]->value().toReal(), -0.05f, 1e-4f);
  EXPECT_NEAR(node.getOutputs()[4]->value().toReal(), 0.4f, 1e-4f);
}

// A stick's [-1, 1] in, and how the base moved back out in the same terms:
// what its wheels report gives back what it was told.
TEST(PhOmniBaseNode, SpeaksAStickAndMeasuresWhatTheWheelsDid) {
  PhOmniBaseNode node;
  node.setNormalized(true);
  node.setMaxSpeed(0.2f);
  node.setMaxTurn(1.0f);
  const auto wheels = wheelsFor(node, 0.5f, -0.25f, 0.4f);
  PhOmniBaseNode plain;
  expectNear(wheels, wheelsFor(plain, 0.1f, -0.05f, 0.4f));

  node.getInputs()[3]->setValue(PhVariant(tensorOf(wheels)));
  node.process();
  EXPECT_NEAR(node.getOutputs()[2]->value().toReal(), 0.5f, 1e-4f);
  EXPECT_NEAR(node.getOutputs()[3]->value().toReal(), -0.25f, 1e-4f);
  EXPECT_NEAR(node.getOutputs()[4]->value().toReal(), 0.4f, 1e-4f);
}

TEST(PhOmniBaseNode, AnyNumberOfWheels) {
  PhOmniBaseNode node;
  node.setWheelAngles("90 -90"); // two, driving the base sideways
  node.setBaseRadius(0.1f);
  expectNear(wheelsFor(node, 0.0f, 0.05f, 0.0f), {1.0f, -1.0f});
  node.setWheelAngles("");
  node.process();
  EXPECT_FALSE(node.getOutputs()[0]->value().isValid()) << "no wheels";
}

TEST(PhSplitVec2Node, TakesAStickApart) {
  PhSplitVec2Node node;
  node.getInputs()[0]->setValue(
      PhVariant(std::make_shared<PhVector2f>(0.25f, -0.75f)));
  node.process();
  EXPECT_FLOAT_EQ(node.getOutputs()[0]->value().toReal(), 0.25f);
  EXPECT_FLOAT_EQ(node.getOutputs()[1]->value().toReal(), -0.75f);
}
