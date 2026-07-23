#include "PhGpioWriteNode.hpp"
#include "PhGraphPort.hpp"
#include "PhPeripheralServer.hpp"
#include "PhPropertyInfo.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include "PhVariant.hpp"
#include <gtest/gtest.h>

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
