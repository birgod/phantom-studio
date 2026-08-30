#include "PhGpioReadNode.hpp"
#include "PhGpioWriteNode.hpp"
#include "PhGraphPort.hpp"
#include "PhI2cNode.hpp"
#include "PhMockPeripheralProvider.hpp"
#include "PhPeripheralServer.hpp"
#include "PhPropertyInfo.hpp"
#include "PhPwmWriteNode.hpp"
#include "PhSpiNode.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include "PhVariant.hpp"
#include <gtest/gtest.h>
#include <memory>

namespace {
// The device the built-in mock publishes, spelled the way a scene stores it.
constexpr const char *kMock = "mock:board";
} // namespace

TEST(PhGpioWriteNode, PinPropertyUsesGpioWidget) {
  PhTypeInfo *type = PhTypeRegistry::getTypeByName("GpioWriteNode");
  ASSERT_NE(type, nullptr);
  PhPropertyInfo *prop = type->getProperty("pin");
  ASSERT_NE(prop, nullptr);
  EXPECT_EQ(prop->getMetadata("widget").toString(), "gpioPin");
}

TEST(PhPeripheralServer, RegistersMockProviderAndItsDevice) {
  PhPeripheralServer server;
  ASSERT_TRUE(server.initialize());

  EXPECT_TRUE(server.hasProvider("mock"));
  ASSERT_EQ(server.listDevices().size(), 1u);
  EXPECT_EQ(server.listDevices().front().id, kMock);
  EXPECT_EQ(server.listDevices().front().provider, "mock");
  EXPECT_FALSE(server.getDevice(kMock).pins.empty());

  server.finalize();
}

// The rule a graph authored on one machine leans on: with one header there is
// nothing to choose, and with two there is nothing to guess.
TEST(PhPeripheralServer, AnUnnamedDeviceIsTheOnlyDeviceThereIs) {
  PhPeripheralServer server;
  ASSERT_TRUE(server.initialize());

  EXPECT_EQ(server.resolveDevice(""), kMock);
  EXPECT_EQ(server.resolveDevice(kMock), kMock);
  EXPECT_EQ(server.resolveDevice("nosuch:board"), "");

  server.registerProvider(std::make_shared<PhMockPeripheralProvider>("mock2"));
  EXPECT_EQ(server.listDevices().size(), 2u);
  EXPECT_EQ(server.resolveDevice(""), ""); // two headers: say which
  EXPECT_EQ(server.resolveDevice("mock2:board"), "mock2:board");

  server.finalize();
}

// The bug this whole axis exists for: two boards both have a pin 17, and
// holding one of them must not hold, drive or read the other.
TEST(PhPeripheralServer, SamePinOnTwoDevicesIsTwoLines) {
  PhPeripheralServer server;
  ASSERT_TRUE(server.initialize());
  auto second = std::make_shared<PhMockPeripheralProvider>("mock2");
  server.registerProvider(second);

  ASSERT_TRUE(server.acquireGpio(kMock, 17, PhGpioConfig{}));
  EXPECT_FALSE(server.isGpioAcquired("mock2:board", 17)); // not the same line
  ASSERT_TRUE(server.acquireGpio("mock2:board", 17, PhGpioConfig{}));

  ASSERT_TRUE(server.writeGpio(kMock, 17, true));
  ASSERT_TRUE(server.writeGpio("mock2:board", 17, false));
  bool level = false;
  ASSERT_TRUE(server.readGpio(kMock, 17, level));
  EXPECT_TRUE(level);
  ASSERT_TRUE(server.readGpio("mock2:board", 17, level));
  EXPECT_FALSE(level);

  // Releasing one leaves the other held.
  server.releaseGpio(kMock, 17);
  EXPECT_FALSE(server.isGpioAcquired(kMock, 17));
  EXPECT_TRUE(server.isGpioAcquired("mock2:board", 17));

  server.finalize();
}

// A device nobody offers is not a fallback to some other device.
TEST(PhPeripheralServer, AnUnknownDeviceOpensNothing) {
  PhPeripheralServer server;
  ASSERT_TRUE(server.initialize());

  EXPECT_FALSE(server.acquireGpio("nosuch:board", 17, PhGpioConfig{}));
  EXPECT_FALSE(server.acquireGpio("", 17, PhGpioConfig{})); // unqualified id
  EXPECT_FALSE(server.isGpioAcquired(kMock, 17));

  server.finalize();
}

// A provider's handles go with it: they are that module's objects, and their
// device stops existing the moment it is unregistered.
TEST(PhPeripheralServer, UnregisteringAProviderDropsItsHandles) {
  PhPeripheralServer server;
  ASSERT_TRUE(server.initialize());
  server.registerProvider(std::make_shared<PhMockPeripheralProvider>("mock2"));

  ASSERT_TRUE(server.acquireGpio(kMock, 17, PhGpioConfig{}));
  ASSERT_TRUE(server.acquireGpio("mock2:board", 17, PhGpioConfig{}));

  server.unregisterProvider("mock2");
  EXPECT_FALSE(server.isGpioAcquired("mock2:board", 17));
  EXPECT_TRUE(server.isGpioAcquired(kMock, 17)); // the other one is untouched

  server.finalize();
}

TEST(PhPeripheralServer, GpioAcquireIsExclusive) {
  PhPeripheralServer server;
  ASSERT_TRUE(server.initialize());

  EXPECT_TRUE(server.acquireGpio(kMock, 17, PhGpioConfig{}));
  EXPECT_TRUE(server.isGpioAcquired(kMock, 17));
  EXPECT_FALSE(
      server.acquireGpio(kMock, 17, PhGpioConfig{})); // second acquire rejected

  server.releaseGpio(kMock, 17);
  EXPECT_FALSE(server.isGpioAcquired(kMock, 17));
  EXPECT_TRUE(
      server.acquireGpio(kMock, 17, PhGpioConfig{})); // free after release

  server.finalize();
}

TEST(PhGpioWriteNode, DrivesPinFromLevelInput) {
  PhPeripheralServer server;
  ASSERT_TRUE(server.initialize());

  PhGpioWriteNode node;
  node.setPeripheralServer(&server);
  node.setPin(17);
  node.start();

  ASSERT_TRUE(server.isGpioAcquired(kMock, 17));

  // LED on.
  node.getInputs()[0]->setValue(PhVariant(true));
  node.process();
  bool level = false;
  ASSERT_TRUE(server.readGpio(kMock, 17, level));
  EXPECT_TRUE(level);
  EXPECT_TRUE(node.getOutputs()[0]->value().toBool());

  // LED off.
  node.getInputs()[0]->setValue(PhVariant(false));
  node.process();
  ASSERT_TRUE(server.readGpio(kMock, 17, level));
  EXPECT_FALSE(level);

  node.stop();
  EXPECT_FALSE(server.isGpioAcquired(kMock, 17)); // released on stop
  server.finalize();
}

TEST(PhGpioWriteNode, ActiveLowInvertsElectricalLevel) {
  PhPeripheralServer server;
  ASSERT_TRUE(server.initialize());

  PhGpioWriteNode node;
  node.setPeripheralServer(&server);
  node.setPin(18);
  node.setActiveLow(true);
  node.start();

  // Logical "on" drives the electrical line low when active-low.
  node.getInputs()[0]->setValue(PhVariant(true));
  node.process();
  bool level = true;
  ASSERT_TRUE(server.readGpio(kMock, 18, level));
  EXPECT_FALSE(level);
  EXPECT_TRUE(
      node.getOutputs()[0]->value().toBool()); // logical state unchanged

  node.stop();
  server.finalize();
}

TEST(PhGpioReadNode, SamplesLevelAndPulsesEdges) {
  PhPeripheralServer server;
  ASSERT_TRUE(server.initialize());
  // A mock we keep a handle to, so the test can inject input transitions.
  auto mock = std::make_shared<PhMockPeripheralProvider>();
  server.registerProvider(mock); // replaces the built-in mock (same name)

  mock->setPinLevel(5, false);

  PhGpioReadNode node;
  node.setPeripheralServer(&server);
  node.setPin(5);
  node.start();
  ASSERT_TRUE(server.isGpioAcquired(kMock, 5));

  node.process();
  EXPECT_FALSE(node.getOutputs()[0]->value().toBool());
  const int64_t rising0 = node.getOutputs()[1]->value().toInteger();

  // Button pressed -> rising edge.
  mock->setPinLevel(5, true);
  node.process();
  EXPECT_TRUE(node.getOutputs()[0]->value().toBool());
  EXPECT_EQ(node.getOutputs()[1]->value().toInteger(), rising0 + 1);

  // Released -> falling edge.
  mock->setPinLevel(5, false);
  node.process();
  EXPECT_FALSE(node.getOutputs()[0]->value().toBool());
  EXPECT_EQ(node.getOutputs()[2]->value().toInteger(), 1);

  node.stop();
  EXPECT_FALSE(server.isGpioAcquired(kMock, 5));
  server.finalize();
}

TEST(PhGpioReadNode, ActiveLowInvertsLogicalLevel) {
  PhPeripheralServer server;
  ASSERT_TRUE(server.initialize());
  auto mock = std::make_shared<PhMockPeripheralProvider>();
  server.registerProvider(mock);

  mock->setPinLevel(6, false); // electrically low == logically pressed

  PhGpioReadNode node;
  node.setPeripheralServer(&server);
  node.setPin(6);
  node.setActiveLow(true);
  node.start();

  node.process();
  EXPECT_TRUE(node.getOutputs()[0]->value().toBool());

  node.stop();
  server.finalize();
}

TEST(PhPwmWriteNode, DrivesDutyFromInput) {
  PhPeripheralServer server;
  ASSERT_TRUE(server.initialize());
  auto mock = std::make_shared<PhMockPeripheralProvider>();
  server.registerProvider(mock);

  PhPwmWriteNode node;
  node.setPeripheralServer(&server);
  node.setPin(18); // a PWM-capable line on the mock board
  node.setFrequency(1000);
  node.start();
  ASSERT_TRUE(server.isPwmAcquired(kMock, 18));

  node.getInputs()[0]->setValue(PhVariant(0.5f));
  node.process();
  EXPECT_FLOAT_EQ(mock->pwmDuty(18), 0.5f);
  EXPECT_FLOAT_EQ(node.getOutputs()[0]->value().toFloat(), 0.5f);

  // Out-of-range duty is clamped to [0,1].
  node.getInputs()[0]->setValue(PhVariant(2.0f));
  node.process();
  EXPECT_FLOAT_EQ(mock->pwmDuty(18), 1.0f);

  node.stop();
  EXPECT_FALSE(server.isPwmAcquired(kMock, 18));
  server.finalize();
}

TEST(PhI2cNode, WriteThenReadRoundTrips) {
  PhPeripheralServer server;
  ASSERT_TRUE(server.initialize());

  PhI2cNode node;
  node.setPeripheralServer(&server);
  node.setBus(1);
  node.setAddress(0x50);
  node.setReadLength(2);
  node.start();
  ASSERT_TRUE(server.isI2cAcquired(kMock, 1));

  // Write two bytes; the mock remembers them per address.
  node.getInputs()[1]->setValue(PhVariant(std::string("AB")));
  node.getInputs()[0]->setValue(PhVariant(std::string("go")));
  node.process();

  auto outs = node.getOutputs();
  EXPECT_TRUE(outs[1]->value().toBool());       // success
  EXPECT_EQ(outs[0]->value().toString(), "AB"); // rx echoes the stored bytes

  node.stop();
  EXPECT_FALSE(server.isI2cAcquired(kMock, 1));
  server.finalize();
}

TEST(PhSpiNode, FullDuplexEchoesTx) {
  PhPeripheralServer server;
  ASSERT_TRUE(server.initialize());

  PhSpiNode node;
  node.setPeripheralServer(&server);
  node.setBus(0);
  node.setChipSelect(0);
  node.start();
  ASSERT_TRUE(server.isSpiAcquired(kMock, 0, 0));

  node.getInputs()[1]->setValue(PhVariant(std::string("\x01\x02\x03")));
  node.getInputs()[0]->setValue(PhVariant(std::string("go")));
  node.process();

  auto outs = node.getOutputs();
  EXPECT_TRUE(outs[1]->value().toBool());
  EXPECT_EQ(outs[0]->value().toString(), "\x01\x02\x03"); // mock echoes MOSI

  node.stop();
  EXPECT_FALSE(server.isSpiAcquired(kMock, 0, 0));
  server.finalize();
}

TEST(PhPeripheralServer, I2cAndSpiAcquireAreExclusive) {
  PhPeripheralServer server;
  ASSERT_TRUE(server.initialize());

  PhI2cConfig i2c;
  i2c.bus = 1;
  EXPECT_TRUE(server.acquireI2c(kMock, i2c));
  EXPECT_FALSE(server.acquireI2c(kMock, i2c)); // same bus, rejected
  server.releaseI2c(kMock, 1);
  EXPECT_TRUE(server.acquireI2c(kMock, i2c));

  PhSpiConfig spi;
  spi.bus = 0;
  spi.cs = 0;
  EXPECT_TRUE(server.acquireSpi(kMock, spi));
  EXPECT_FALSE(server.acquireSpi(kMock, spi));
  // A different chip-select on the same bus is a distinct device.
  PhSpiConfig spi1 = spi;
  spi1.cs = 1;
  EXPECT_TRUE(server.acquireSpi(kMock, spi1));

  server.finalize();
}

TEST(PhPeripheralNodes, PinPropertiesUseGpioWidget) {
  for (const char *typeName : {"GpioReadNode", "PwmWriteNode"}) {
    PhTypeInfo *type = PhTypeRegistry::getTypeByName(typeName);
    ASSERT_NE(type, nullptr) << typeName;
    PhPropertyInfo *prop = type->getProperty("pin");
    ASSERT_NE(prop, nullptr) << typeName;
    EXPECT_EQ(prop->getMetadata("widget").toString(), "gpioPin") << typeName;
  }
}

// Every peripheral node says which header it drives, and every pin picker says
// which property answers that -- without the pair the panel offers one board's
// pins for another board's node.
TEST(PhPeripheralNodes, EveryNodeNamesItsDevice) {
  for (const char *typeName : {"GpioReadNode", "GpioWriteNode", "PwmWriteNode",
                               "I2cNode", "SpiNode"}) {
    PhTypeInfo *type = PhTypeRegistry::getTypeByName(typeName);
    ASSERT_NE(type, nullptr) << typeName;
    PhPropertyInfo *device = type->getProperty("device");
    ASSERT_NE(device, nullptr) << typeName;
    EXPECT_EQ(device->getMetadata("widget").toString(), "peripheralDevice")
        << typeName;

    if (PhPropertyInfo *pin = type->getProperty("pin"))
      EXPECT_EQ(pin->getMetadata("widgetSource").toString(), "device")
          << typeName;
  }
}

// A node pointed at a header that is not there does nothing rather than
// something on a different header.
TEST(PhGpioWriteNode, RefusesADeviceThatIsNotThere) {
  PhPeripheralServer server;
  ASSERT_TRUE(server.initialize());

  PhGpioWriteNode node;
  node.setPeripheralServer(&server);
  node.setDevice("nosuch:board");
  node.setPin(17);
  node.start();

  EXPECT_FALSE(server.isGpioAcquired(kMock, 17));
  EXPECT_FALSE(server.isGpioAcquired("nosuch:board", 17));

  node.stop();
  server.finalize();
}

// Two nodes on the same pin number of two headers drive two lines.
TEST(PhGpioWriteNode, DrivesOnlyItsOwnDevice) {
  PhPeripheralServer server;
  ASSERT_TRUE(server.initialize());
  auto second = std::make_shared<PhMockPeripheralProvider>("mock2");
  server.registerProvider(second);

  PhGpioWriteNode first;
  first.setPeripheralServer(&server);
  first.setDevice(kMock);
  first.setPin(17);
  first.start();

  PhGpioWriteNode other;
  other.setPeripheralServer(&server);
  other.setDevice("mock2:board");
  other.setPin(17);
  other.start();

  ASSERT_TRUE(server.isGpioAcquired(kMock, 17));
  ASSERT_TRUE(server.isGpioAcquired("mock2:board", 17));

  first.getInputs()[0]->setValue(PhVariant(true));
  first.process();
  other.getInputs()[0]->setValue(PhVariant(false));
  other.process();

  bool level = false;
  ASSERT_TRUE(server.readGpio(kMock, 17, level));
  EXPECT_TRUE(level);
  EXPECT_FALSE(second->pinLevel(17)); // the other board stayed low

  first.stop();
  other.stop();
  server.finalize();
}
