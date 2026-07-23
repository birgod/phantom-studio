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

TEST(PhGpioWriteNode, PinPropertyUsesGpioWidget) {
  PhTypeInfo *type = PhTypeRegistry::getTypeByName("PhGpioWriteNode");
  ASSERT_NE(type, nullptr);
  PhPropertyInfo *prop = type->getProperty("pin");
  ASSERT_NE(prop, nullptr);
  EXPECT_EQ(prop->getMetadata("widget").toString(), "gpioPin");
}

TEST(PhPeripheralServer, RegistersMockProviderAndBoard) {
  PhPeripheralServer server;
  ASSERT_TRUE(server.initialize());

  EXPECT_TRUE(server.hasProvider("mock"));
  EXPECT_EQ(server.getActiveProviderName(), "mock");
  EXPECT_FALSE(server.board().pins.empty());

  server.finalize();
}

TEST(PhPeripheralServer, GpioAcquireIsExclusive) {
  PhPeripheralServer server;
  ASSERT_TRUE(server.initialize());

  EXPECT_TRUE(server.acquireGpio(17, PhGpioConfig{}));
  EXPECT_TRUE(server.isGpioAcquired(17));
  EXPECT_FALSE(server.acquireGpio(17, PhGpioConfig{})); // second acquire rejected

  server.releaseGpio(17);
  EXPECT_FALSE(server.isGpioAcquired(17));
  EXPECT_TRUE(server.acquireGpio(17, PhGpioConfig{})); // free again after release

  server.finalize();
}

TEST(PhGpioWriteNode, DrivesPinFromLevelInput) {
  PhPeripheralServer server;
  ASSERT_TRUE(server.initialize());

  PhGpioWriteNode node;
  node.setPeripheralServer(&server);
  node.setPin(17);
  node.start();

  ASSERT_TRUE(server.isGpioAcquired(17));

  // LED on.
  node.getInputs()[0]->setValue(PhVariant(true));
  node.process();
  bool level = false;
  ASSERT_TRUE(server.readGpio(17, level));
  EXPECT_TRUE(level);
  EXPECT_TRUE(node.getOutputs()[0]->value().toBool());

  // LED off.
  node.getInputs()[0]->setValue(PhVariant(false));
  node.process();
  ASSERT_TRUE(server.readGpio(17, level));
  EXPECT_FALSE(level);

  node.stop();
  EXPECT_FALSE(server.isGpioAcquired(17)); // released on stop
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
  ASSERT_TRUE(server.readGpio(18, level));
  EXPECT_FALSE(level);
  EXPECT_TRUE(node.getOutputs()[0]->value().toBool()); // logical state unchanged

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
  ASSERT_TRUE(server.isGpioAcquired(5));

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
  EXPECT_FALSE(server.isGpioAcquired(5));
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
  ASSERT_TRUE(server.isPwmAcquired(18));

  node.getInputs()[0]->setValue(PhVariant(0.5f));
  node.process();
  EXPECT_FLOAT_EQ(mock->pwmDuty(18), 0.5f);
  EXPECT_FLOAT_EQ(node.getOutputs()[0]->value().toFloat(), 0.5f);

  // Out-of-range duty is clamped to [0,1].
  node.getInputs()[0]->setValue(PhVariant(2.0f));
  node.process();
  EXPECT_FLOAT_EQ(mock->pwmDuty(18), 1.0f);

  node.stop();
  EXPECT_FALSE(server.isPwmAcquired(18));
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
  ASSERT_TRUE(server.isI2cAcquired(1));

  // Write two bytes; the mock remembers them per address.
  node.getInputs()[1]->setValue(PhVariant(std::string("AB")));
  node.getInputs()[0]->setValue(PhVariant(std::string("go")));
  node.process();

  auto outs = node.getOutputs();
  EXPECT_TRUE(outs[1]->value().toBool());     // success
  EXPECT_EQ(outs[0]->value().toString(), "AB"); // rx echoes the stored bytes

  node.stop();
  EXPECT_FALSE(server.isI2cAcquired(1));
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
  ASSERT_TRUE(server.isSpiAcquired(0, 0));

  node.getInputs()[1]->setValue(PhVariant(std::string("\x01\x02\x03")));
  node.getInputs()[0]->setValue(PhVariant(std::string("go")));
  node.process();

  auto outs = node.getOutputs();
  EXPECT_TRUE(outs[1]->value().toBool());
  EXPECT_EQ(outs[0]->value().toString(), "\x01\x02\x03"); // mock echoes MOSI

  node.stop();
  EXPECT_FALSE(server.isSpiAcquired(0, 0));
  server.finalize();
}

TEST(PhPeripheralServer, I2cAndSpiAcquireAreExclusive) {
  PhPeripheralServer server;
  ASSERT_TRUE(server.initialize());

  PhI2cConfig i2c;
  i2c.bus = 1;
  EXPECT_TRUE(server.acquireI2c(i2c));
  EXPECT_FALSE(server.acquireI2c(i2c)); // second acquire of the same bus rejected
  server.releaseI2c(1);
  EXPECT_TRUE(server.acquireI2c(i2c));

  PhSpiConfig spi;
  spi.bus = 0;
  spi.cs = 0;
  EXPECT_TRUE(server.acquireSpi(spi));
  EXPECT_FALSE(server.acquireSpi(spi));
  // A different chip-select on the same bus is a distinct device.
  PhSpiConfig spi1 = spi;
  spi1.cs = 1;
  EXPECT_TRUE(server.acquireSpi(spi1));

  server.finalize();
}

TEST(PhPeripheralNodes, PinPropertiesUseGpioWidget) {
  for (const char *typeName : {"PhGpioReadNode", "PhPwmWriteNode"}) {
    PhTypeInfo *type = PhTypeRegistry::getTypeByName(typeName);
    ASSERT_NE(type, nullptr) << typeName;
    PhPropertyInfo *prop = type->getProperty("pin");
    ASSERT_NE(prop, nullptr) << typeName;
    EXPECT_EQ(prop->getMetadata("widget").toString(), "gpioPin") << typeName;
  }
}
