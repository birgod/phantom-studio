#include "PhActuator.hpp"
#include "PhActuatorNode.hpp"
#include "PhGraphPort.hpp"
#include "PhPinAccess.hpp"
#include "PhPinActuators.hpp"
#include "PhPinHandles.hpp"
#include "PhPinHeaderResource.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include "PhVariant.hpp"
#include <cmath>
#include <gtest/gtest.h>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <numbers>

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

std::shared_ptr<PhDeviceResource>
asDevice(const std::shared_ptr<PhDeviceResource> &device) {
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
  node.load();
  EXPECT_TRUE(servo->isStreaming());
  node.start();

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
  node.stop();
  node.unload();
  EXPECT_FLOAT_EQ(header->duty(18), 0.0f);
  EXPECT_FALSE(servo->isStreaming());
}

TEST(PhActuatorNode, ReportsFeedbackWhenTheDeviceHasIt) {
  // A device that measures where it got to, as a smart servo does.
  class SmartServo : public PhDeviceResource {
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
  node.load();
  node.getInputs()[0]->setValue(PhVariant(1.0f));
  node.process();
  EXPECT_TRUE(node.getOutputs()[2]->value().toBool());
  EXPECT_FLOAT_EQ(node.getOutputs()[1]->value().toFloat(), 0.5f);
  node.unload();
}
