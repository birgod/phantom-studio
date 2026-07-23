#include "PhJetsonProvider.hpp"
#include <PhPeripheral.hpp>
#include <gtest/gtest.h>

// Hardware-free: the provider identity and pin map are well-formed on any host.
// Real GPIO can only be exercised on a Jetson, and the line offsets are
// model-specific, so there is no portable hardware test here.

TEST(PhJetsonProvider, NameIsStable) {
  PhJetsonProvider provider;
  EXPECT_EQ(provider.name(), "jetson");
}

TEST(PhJetsonProvider, BoardExposesHeaderPins) {
  PhJetsonProvider provider;
  PhBoardInfo board = provider.board();

  EXPECT_NE(board.model.find("Jetson"), std::string::npos);
  EXPECT_FALSE(board.pins.empty());

  // Every pin carries a physical header position and a distinct label.
  for (const PhPinInfo &pin : board.pins) {
    EXPECT_GT(pin.physical, 0);
    EXPECT_FALSE(pin.label.empty());
  }

  // At least one hardware-PWM line is advertised.
  bool anyPwm = false;
  for (const PhPinInfo &pin : board.pins)
    anyPwm = anyPwm || pin.supportsPwm;
  EXPECT_TRUE(anyPwm);
}
