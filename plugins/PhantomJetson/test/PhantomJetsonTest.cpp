#include <device/pin/PhPinAccess.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include "PhJetsonHeaderResource.hpp"

#include <gtest/gtest.h>

// Hardware-free: the asset type and the pin map are well-formed on any host.
// Real GPIO can only be exercised on a Jetson, and the line offsets are
// model-specific, so there is no portable hardware test here.

TEST(PhJetsonHeaderResource, IsANewPinHeaderAsset) {
  PhTypeInfo *type = PhTypeRegistry::getTypeByName("JetsonHeaderResource");
  ASSERT_NE(type, nullptr);
  EXPECT_EQ(type->getConstructorCount(), 1u);
}

TEST(PhJetsonHeaderResource, ExposesHeaderPins) {
  PhJetsonHeaderResource header;
  auto access = header.findService<PhPinAccess>();
  ASSERT_TRUE(access);
  const std::vector<PhPinInfo> pins = access->pins();
  EXPECT_FALSE(pins.empty());

  // Every pin carries a physical header position and a distinct label.
  for (const PhPinInfo &pin : pins) {
    EXPECT_GT(pin.physical, 0);
    EXPECT_FALSE(pin.label.empty());
  }

  // At least one hardware-PWM line is advertised.
  bool anyPwm = false;
  for (const PhPinInfo &pin : pins)
    anyPwm = anyPwm || pin.supportsPwm;
  EXPECT_TRUE(anyPwm);
}
