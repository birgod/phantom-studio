#include "device/pin/PhPinAccess.hpp"
#include "device/pin/PhPinHandles.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/nodes/device/PhAnalogReadNode.hpp"
#include "graph/nodes/device/PhGpioReadNode.hpp"
#include "graph/nodes/device/PhGpioWriteNode.hpp"
#include "graph/nodes/device/PhI2cNode.hpp"
#include "graph/nodes/device/PhPwmWriteNode.hpp"
#include "graph/nodes/device/PhSpiNode.hpp"
#include "reflection/PhMeta.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "reflection/PhVariant.hpp"
#include "resource/device/PhPinHeaderResource.hpp"

#include <map>
#include <memory>
#include <mutex>

#include <gtest/gtest.h>

namespace {

// What a plugin writes for a kind of header, simulated in memory: GPIO is
// loopback (a write is seen by a later read), setPinLevel() injects an input
// transition, PWM records the duty, I2C remembers what was written per
// address, SPI echoes. Everything else is PhPinHeaderResource's.
class MockHeader : public PhPinHeaderResource {
public:
  struct State {
    std::mutex mutex;
    std::map<int, bool> gpio;
    std::map<int, float> pwm;
    std::map<int, float> analog;
    std::map<int, std::string> i2c;
    int opens = 0;
  };

  std::shared_ptr<State> state = std::make_shared<State>();
  bool attached = true;

  ~MockHeader() override { closePins(); }

  void setPinLevel(int pin, bool level) {
    std::lock_guard<std::mutex> lock(state->mutex);
    state->gpio[pin] = level;
  }
  bool pinLevel(int pin) {
    std::lock_guard<std::mutex> lock(state->mutex);
    return state->gpio[pin];
  }
  float pwmDuty(int pin) {
    std::lock_guard<std::mutex> lock(state->mutex);
    return state->pwm[pin];
  }
  int opens() {
    std::lock_guard<std::mutex> lock(state->mutex);
    return state->opens;
  }

  // What a property setter does when the header it names changes.
  void retarget() { pinsChanged(); }

protected:
  // A Raspberry-Pi-like header: BCM 0..27, PWM on the four hardware lines.
  std::vector<PhPinInfo> pinMap() const override {
    std::vector<PhPinInfo> pins;
    if (!attached)
      return pins;
    for (int bcm = 0; bcm <= 27; ++bcm) {
      PhPinInfo pin;
      pin.number = bcm;
      pin.label = "GPIO" + std::to_string(bcm);
      pin.supportsPwm = bcm == 12 || bcm == 13 || bcm == 18 || bcm == 19;
      pin.supportsAnalog = bcm == 26 || bcm == 27;
      pins.push_back(pin);
    }
    return pins;
  }

  std::unique_ptr<PhGpioLine> openGpio(int pin,
                                       const PhGpioConfig &config) override {
    if (!attached || pin < 0 || pin > 27)
      return nullptr;
    std::lock_guard<std::mutex> lock(state->mutex);
    ++state->opens;
    // Only an output seeds the line; an input keeps whatever was injected.
    if (config.direction == PhPinDirection::Output)
      state->gpio[pin] = config.initialLevel;
    return std::make_unique<Line>(state, pin);
  }

  std::unique_ptr<PhPwmChannel> openPwm(int pin,
                                        const PhPwmConfig &config) override {
    if (!attached || !(pin == 12 || pin == 13 || pin == 18 || pin == 19))
      return nullptr;
    auto channel = std::make_unique<Pwm>(state, pin);
    channel->setDuty(config.duty);
    return channel;
  }

  std::unique_ptr<PhAnalogInput> openAnalog(int pin) override {
    return attached && (pin == 26 || pin == 27)
               ? std::make_unique<Analog>(state, pin)
               : nullptr;
  }

  std::unique_ptr<PhI2cBus> openI2c(const PhI2cConfig &) override {
    return attached ? std::make_unique<I2c>(state) : nullptr;
  }

  std::unique_ptr<PhSpiBus> openSpi(const PhSpiConfig &) override {
    return attached ? std::make_unique<Spi>() : nullptr;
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
      _state->pwm[_pin] = duty;
      return true;
    }
    bool setFrequency(int) override { return true; }
    bool enable(bool) override { return true; }

  private:
    std::shared_ptr<State> _state;
    int _pin;
  };

  class Analog : public PhAnalogInput {
  public:
    Analog(std::shared_ptr<State> state, int pin)
        : _state(std::move(state)), _pin(pin) {}
    bool read(float &level) override {
      std::lock_guard<std::mutex> lock(_state->mutex);
      const auto it = _state->analog.find(_pin);
      if (it == _state->analog.end())
        return false;
      level = it->second;
      return true;
    }

  private:
    std::shared_ptr<State> _state;
    int _pin;
  };

  class I2c : public PhI2cBus {
  public:
    explicit I2c(std::shared_ptr<State> state) : _state(std::move(state)) {}
    bool transfer(int address, const std::string &tx, std::string &rx,
                  size_t readLength) override {
      std::lock_guard<std::mutex> lock(_state->mutex);
      if (!tx.empty())
        _state->i2c[address] = tx;
      rx = _state->i2c[address].substr(0, readLength);
      rx.resize(readLength, '\0');
      return true;
    }

  private:
    std::shared_ptr<State> _state;
  };

  class Spi : public PhSpiBus {
  public:
    bool transfer(const std::string &tx, std::string &rx) override {
      rx = tx;
      return true;
    }
  };
};

std::shared_ptr<PhSensorSourceResource>
asDevice(const std::shared_ptr<MockHeader> &header) {
  return header;
}

std::shared_ptr<PhPinAccess> pinsOf(PhSensorSourceResource &device) {
  return device.findService<PhPinAccess>();
}

} // namespace

// ── The header device ────────────────────────────────────────────────────

TEST(PhPinHeaderResource, OffersPinAccess) {
  MockHeader header;
  auto pins = pinsOf(header);
  ASSERT_TRUE(pins);
  EXPECT_EQ(header.serviceNames(), std::vector<std::string>{"pins/Pins"});
  EXPECT_EQ(pins->pins().size(), 28u);

  // The base is no device of its own: a plugin's header type is.
  PhTypeInfo *base = PhTypeRegistry::findType("PinHeaderResource");
  ASSERT_NE(base, nullptr);
  EXPECT_EQ(base->constructorCount(), 0u);
}

TEST(PhPinHeaderResource, ListsItsPinsForAPicker) {
  MockHeader header;
  const std::string all = header.pinOptions();
  EXPECT_NE(all.find("17\tGPIO17"), std::string::npos);

  const std::string pwm = phPinOptions(pinsOf(header)->pins(), PhPinUse::Pwm);
  EXPECT_EQ(pwm, "12\tGPIO12\n13\tGPIO13\n18\tGPIO18\n19\tGPIO19");
}

TEST(PhPinHeaderResource, AClaimIsExclusive) {
  MockHeader header;
  auto pins = pinsOf(header);

  EXPECT_TRUE(pins->acquireGpio(17, PhGpioConfig{}));
  EXPECT_TRUE(pins->isGpioAcquired(17));
  EXPECT_FALSE(pins->acquireGpio(17, PhGpioConfig{})); // second one refused

  pins->releaseGpio(17);
  EXPECT_FALSE(pins->isGpioAcquired(17));
  EXPECT_TRUE(pins->acquireGpio(17, PhGpioConfig{})); // free after release

  PhI2cConfig i2c;
  i2c.bus = 1;
  EXPECT_TRUE(pins->acquireI2c(i2c));
  EXPECT_FALSE(pins->acquireI2c(i2c)); // same bus
  pins->releaseI2c(1);
  EXPECT_TRUE(pins->acquireI2c(i2c));

  PhSpiConfig spi;
  EXPECT_TRUE(pins->acquireSpi(spi));
  EXPECT_FALSE(pins->acquireSpi(spi));
  PhSpiConfig otherSelect = spi;
  otherSelect.cs = 1; // another chip on the same bus
  EXPECT_TRUE(pins->acquireSpi(otherSelect));
}

// The reason a pin is always named with its device: two headers both have a
// pin 17, and holding one must not hold, drive or read the other.
TEST(PhPinHeaderResource, SamePinOnTwoHeadersIsTwoLines) {
  MockHeader a, b;
  auto pinsA = pinsOf(a);
  auto pinsB = pinsOf(b);

  ASSERT_TRUE(pinsA->acquireGpio(17, PhGpioConfig{}));
  EXPECT_FALSE(pinsB->isGpioAcquired(17));
  ASSERT_TRUE(pinsB->acquireGpio(17, PhGpioConfig{}));

  ASSERT_TRUE(pinsA->writeGpio(17, true));
  ASSERT_TRUE(pinsB->writeGpio(17, false));
  EXPECT_TRUE(a.pinLevel(17));
  EXPECT_FALSE(b.pinLevel(17));
}

TEST(PhPinHeaderResource, WhatTheHeaderCannotOpenIsNotClaimed) {
  MockHeader header;
  auto pins = pinsOf(header);
  EXPECT_FALSE(pins->acquireGpio(40, PhGpioConfig{})); // no such pin
  EXPECT_FALSE(pins->isGpioAcquired(40));
  EXPECT_FALSE(pins->acquirePwm(17, PhPwmConfig{})); // no PWM on it
  EXPECT_FALSE(pins->writeGpio(5, true));            // never claimed
}

// Retargeting a header in use (another cable chosen) closes the handles but
// not the claims: each reopens, as it was asked for, on its next use.
TEST(PhPinHeaderResource, ARetargetedHeaderReopensItsClaims) {
  MockHeader header;
  auto pins = pinsOf(header);
  PhGpioConfig output;
  output.direction = PhPinDirection::Output;
  ASSERT_TRUE(pins->acquireGpio(17, output));
  EXPECT_EQ(header.opens(), 1);

  header.retarget();
  EXPECT_TRUE(pins->isGpioAcquired(17)); // still the holder's
  EXPECT_EQ(header.opens(), 1);          // reopened on use, not before

  EXPECT_TRUE(pins->writeGpio(17, true));
  EXPECT_EQ(header.opens(), 2);
  EXPECT_TRUE(header.pinLevel(17));

  // A header that went away fails the use and keeps the claim for when it is
  // back.
  header.attached = false;
  header.retarget();
  EXPECT_FALSE(pins->writeGpio(17, false));
  header.attached = true;
  EXPECT_TRUE(pins->writeGpio(17, false));
}

TEST(PhPinHeaderResource, AHeaderNobodyUsesDrivesNothing) {
  auto header = std::make_shared<MockHeader>();
  header->enable();
  EXPECT_TRUE(header->isStreaming());
  auto pins = pinsOf(*header);
  ASSERT_TRUE(pins->acquireGpio(17, PhGpioConfig{}));

  header->disable();
  EXPECT_FALSE(header->isStreaming());
  EXPECT_FALSE(pins->isGpioAcquired(17));
}

TEST(PhPinHeaderResource, AHeaderThatIsNotThereIsNotStreaming) {
  auto header = std::make_shared<MockHeader>();
  header->attached = false;
  header->enable();
  EXPECT_FALSE(header->isStreaming());
  header->attached = true;
  header->retarget();
  EXPECT_TRUE(header->isStreaming());
  header->disable();
}

// What a plugin does in finalize(): its handles go with it, and nothing of its
// code is called after.
TEST(PhPinHeaderResource, ClosingAPluginsHeadersDropsTheirClaims) {
  MockHeader picked, other;
  ASSERT_TRUE(pinsOf(picked)->acquireGpio(17, PhGpioConfig{}));
  ASSERT_TRUE(pinsOf(other)->acquireGpio(17, PhGpioConfig{}));

  PhPinHeaderResource::closeAll(
      [&](PhPinHeaderResource &header) { return &header == &picked; });
  EXPECT_FALSE(pinsOf(picked)->isGpioAcquired(17));
  EXPECT_FALSE(pinsOf(picked)->acquireGpio(17, PhGpioConfig{}));
  EXPECT_TRUE(pinsOf(picked)->pins().empty());
  EXPECT_TRUE(pinsOf(other)->isGpioAcquired(17)); // another plugin's is kept
}

// ── Nodes ────────────────────────────────────────────────────────────────

TEST(PhPinNodes, EveryNodeNamesItsDevice) {
  for (const char *typeName : {"GpioReadNode", "GpioWriteNode", "PwmWriteNode",
                               "I2cNode", "SpiNode"}) {
    PhTypeInfo *type = PhTypeRegistry::findType(typeName);
    ASSERT_NE(type, nullptr) << typeName;
    EXPECT_TRUE(type->isDerivedFrom(PhTypeRegistry::findType("PinNode")))
        << typeName;
  }
}

// The pin dropdown is the device's own pins -- and for PWM, only those that
// can do it -- so a node is never offered a line its header does not have.
TEST(PhPinNodes, ThePinPickerOffersTheDevicesPins) {
  auto header = std::make_shared<MockHeader>();
  PhGpioWriteNode gpio;
  PhPwmWriteNode pwm;
  EXPECT_EQ(gpio.pinOptions(), ""); // no device, nothing to offer

  gpio.setDevice(asDevice(header));
  pwm.setDevice(asDevice(header));
  EXPECT_EQ(gpio.pinOptions(), header->pinOptions());
  EXPECT_EQ(pwm.pwmPinOptions(),
            "12\tGPIO12\n13\tGPIO13\n18\tGPIO18\n19\tGPIO19");

  for (const char *typeName :
       {"GpioReadNode", "GpioWriteNode", "PwmWriteNode"}) {
    PhTypeInfo *type = PhTypeRegistry::findType(typeName);
    PhPropertyInfo *pin = type->findProperty("pin");
    ASSERT_NE(pin, nullptr) << typeName;
    EXPECT_FALSE(pin->meta(PhMeta::OptionsMethod).empty()) << typeName;
  }
}

TEST(PhGpioWriteNode, DrivesPinFromLevelInput) {
  auto header = std::make_shared<MockHeader>();
  PhGpioWriteNode node;
  node.setDevice(asDevice(header));
  node.setPin(17);
  node.loadNode(); // the header is in use while the graph is loaded
  EXPECT_TRUE(header->isStreaming());
  node.startNode();
  ASSERT_TRUE(pinsOf(*header)->isGpioAcquired(17));

  node.inputs()[0]->setValue(PhVariant(true));
  node.process();
  EXPECT_TRUE(header->pinLevel(17));
  EXPECT_TRUE(node.outputs()[0]->value().toBool());

  node.inputs()[0]->setValue(PhVariant(false));
  node.process();
  EXPECT_FALSE(header->pinLevel(17));

  node.stopNode();
  EXPECT_FALSE(pinsOf(*header)->isGpioAcquired(17)); // released on stop
  node.unloadNode();
  EXPECT_FALSE(header->isStreaming());
}

TEST(PhGpioWriteNode, ActiveLowInvertsElectricalLevel) {
  auto header = std::make_shared<MockHeader>();
  PhGpioWriteNode node;
  node.setDevice(asDevice(header));
  node.setPin(18);
  node.setActiveLow(true);
  node.loadNode();
  node.startNode();
  EXPECT_TRUE(header->pinLevel(18)); // off, which is high when active-low

  node.inputs()[0]->setValue(PhVariant(true));
  node.process();
  EXPECT_FALSE(header->pinLevel(18));
  EXPECT_TRUE(node.outputs()[0]->value().toBool()); // logical state

  node.stopNode();
  node.unloadNode();
}

// Two nodes on pin 17 of two headers drive two lines.
TEST(PhGpioWriteNode, DrivesOnlyItsOwnDevice) {
  auto a = std::make_shared<MockHeader>();
  auto b = std::make_shared<MockHeader>();
  PhGpioWriteNode first, other;
  first.setDevice(asDevice(a));
  other.setDevice(asDevice(b));
  first.setPin(17);
  other.setPin(17);
  for (PhGpioWriteNode *node : {&first, &other}) {
    node->loadNode();
    node->startNode();
  }

  first.inputs()[0]->setValue(PhVariant(true));
  first.process();
  other.inputs()[0]->setValue(PhVariant(false));
  other.process();
  EXPECT_TRUE(a->pinLevel(17));
  EXPECT_FALSE(b->pinLevel(17));

  for (PhGpioWriteNode *node : {&first, &other}) {
    node->stopNode();
    node->unloadNode();
  }
}

// A node with no header, or with a device that has no pins, drives nothing
// rather than something somewhere else.
TEST(PhGpioWriteNode, WithoutAHeaderDoesNothing) {
  PhGpioWriteNode node;
  node.setPin(17);
  node.loadNode();
  node.startNode();
  node.inputs()[0]->setValue(PhVariant(true));
  node.process();
  EXPECT_FALSE(node.outputs()[0]->value().isValid());
  node.stopNode();
  node.unloadNode();
}

TEST(PhGpioReadNode, SamplesLevelAndPulsesEdges) {
  auto header = std::make_shared<MockHeader>();
  header->setPinLevel(5, false);

  PhGpioReadNode node;
  node.setDevice(asDevice(header));
  node.setPin(5);
  node.loadNode();
  node.startNode();
  ASSERT_TRUE(pinsOf(*header)->isGpioAcquired(5));

  node.process();
  EXPECT_FALSE(node.outputs()[0]->value().toBool());
  const int64_t rising0 = node.outputs()[1]->value().toInteger();

  // Button pressed -> rising edge.
  header->setPinLevel(5, true);
  node.process();
  EXPECT_TRUE(node.outputs()[0]->value().toBool());
  EXPECT_EQ(node.outputs()[1]->value().toInteger(), rising0 + 1);

  // Released -> falling edge.
  header->setPinLevel(5, false);
  node.process();
  EXPECT_FALSE(node.outputs()[0]->value().toBool());
  EXPECT_EQ(node.outputs()[2]->value().toInteger(), 1);

  node.stopNode();
  EXPECT_FALSE(pinsOf(*header)->isGpioAcquired(5));
  node.unloadNode();
}

TEST(PhGpioReadNode, ActiveLowInvertsLogicalLevel) {
  auto header = std::make_shared<MockHeader>();
  header->setPinLevel(6, false); // electrically low == logically pressed

  PhGpioReadNode node;
  node.setDevice(asDevice(header));
  node.setPin(6);
  node.setActiveLow(true);
  node.loadNode();
  node.startNode();

  node.process();
  EXPECT_TRUE(node.outputs()[0]->value().toBool());

  node.stopNode();
  node.unloadNode();
}

TEST(PhPwmWriteNode, DrivesDutyFromInput) {
  auto header = std::make_shared<MockHeader>();
  PhPwmWriteNode node;
  node.setDevice(asDevice(header));
  node.setPin(18);
  node.setFrequency(1000);
  node.loadNode();
  node.startNode();
  ASSERT_TRUE(pinsOf(*header)->isPwmAcquired(18));

  node.inputs()[0]->setValue(PhVariant(0.5f));
  node.process();
  EXPECT_FLOAT_EQ(header->pwmDuty(18), 0.5f);
  EXPECT_FLOAT_EQ(node.outputs()[0]->value().toFloat(), 0.5f);

  // Out-of-range duty is clamped to [0,1].
  node.inputs()[0]->setValue(PhVariant(2.0f));
  node.process();
  EXPECT_FLOAT_EQ(header->pwmDuty(18), 1.0f);

  // A retarget reopens the channel at the duty it was left at.
  header->retarget();
  node.inputs()[0]->setValue(PhVariant(0.25f));
  node.process();
  EXPECT_FLOAT_EQ(header->pwmDuty(18), 0.25f);

  node.stopNode();
  EXPECT_FALSE(pinsOf(*header)->isPwmAcquired(18));
  node.unloadNode();
}

TEST(PhAnalogReadNode, PutsOutTheVoltageOnceMeasured) {
  auto header = std::make_shared<MockHeader>();
  PhAnalogReadNode node;
  node.setDevice(asDevice(header));
  EXPECT_EQ(node.analogPinOptions(), "26\tGPIO26\n27\tGPIO27");
  node.setPin(26);
  node.loadNode();
  node.startNode();
  ASSERT_TRUE(pinsOf(*header)->isAnalogAcquired(26));
  EXPECT_FALSE(pinsOf(*header)->acquireAnalog(26));

  node.process();
  EXPECT_FALSE(node.outputs()[0]->value().isValid());

  {
    std::lock_guard<std::mutex> lock(header->state->mutex);
    header->state->analog[26] = 0.25f;
  }
  node.process();
  EXPECT_FLOAT_EQ(node.outputs()[0]->value().toFloat(), 0.25f);

  node.stopNode();
  EXPECT_FALSE(pinsOf(*header)->isAnalogAcquired(26));
  node.unloadNode();
}

// A pin that measures nothing is refused, not read as zero.
TEST(PhAnalogReadNode, WithADigitalPinPutsOutNothing) {
  auto header = std::make_shared<MockHeader>();
  PhAnalogReadNode node;
  node.setDevice(asDevice(header));
  node.setPin(5);
  node.loadNode();
  node.startNode();
  node.process();
  EXPECT_FALSE(node.outputs()[0]->value().isValid());
  node.stopNode();
  node.unloadNode();
}

TEST(PhI2cNode, WriteThenReadRoundTrips) {
  auto header = std::make_shared<MockHeader>();
  PhI2cNode node;
  node.setDevice(asDevice(header));
  node.setBus(1);
  node.setAddress(0x50);
  node.setReadLength(2);
  node.loadNode();
  node.startNode();
  ASSERT_TRUE(pinsOf(*header)->isI2cAcquired(1));

  node.inputs()[1]->setValue(PhVariant(std::string("AB")));
  node.inputs()[0]->setValue(PhVariant(std::string("go")));
  node.process();

  auto outs = node.outputs();
  EXPECT_TRUE(outs[1]->value().toBool());
  EXPECT_EQ(outs[0]->value().toString(), "AB");

  node.stopNode();
  EXPECT_FALSE(pinsOf(*header)->isI2cAcquired(1));
  node.unloadNode();
}

TEST(PhSpiNode, FullDuplexEchoesTx) {
  auto header = std::make_shared<MockHeader>();
  PhSpiNode node;
  node.setDevice(asDevice(header));
  node.setBus(0);
  node.setChipSelect(0);
  node.loadNode();
  node.startNode();
  ASSERT_TRUE(pinsOf(*header)->isSpiAcquired(0, 0));

  node.inputs()[1]->setValue(PhVariant(std::string("\x01\x02\x03")));
  node.inputs()[0]->setValue(PhVariant(std::string("go")));
  node.process();

  auto outs = node.outputs();
  EXPECT_TRUE(outs[1]->value().toBool());
  EXPECT_EQ(outs[0]->value().toString(), "\x01\x02\x03");

  node.stopNode();
  EXPECT_FALSE(pinsOf(*header)->isSpiAcquired(0, 0));
  node.unloadNode();
}
