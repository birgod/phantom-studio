#include "PhFtdi.hpp"
#include "PhFtdiIo.hpp"
#include "PhFtdiProvider.hpp"

#include <algorithm>
#include <cstdio>
#include <gtest/gtest.h>

// ── The part behind a USB id ───────────────────────────────────────────────

// 0x6010 is the one ambiguous id in the family, and the two parts behind it are
// not interchangeable: the H has three-phase clocking and a 60 MHz clock, the D
// has neither. libftdi tells them apart by bcdDevice and so does this.
TEST(PhantomFtdiTest, TheOneAmbiguousUsbIdIsResolvedByRevision) {
  EXPECT_EQ(phFtdiChipFor(0x6010, 0x0500), PhFtdiChip::FT2232D);
  EXPECT_EQ(phFtdiChipFor(0x6010, 0x0700), PhFtdiChip::FT2232H);
  EXPECT_EQ(phFtdiChipFor(0x6014, 0x0900), PhFtdiChip::FT232H);
  EXPECT_EQ(phFtdiChipFor(0x6011, 0x0800), PhFtdiChip::FT4232H);
  EXPECT_EQ(phFtdiChipFor(0x6001, 0x0600), PhFtdiChip::FT232R);
  EXPECT_EQ(phFtdiChipFor(0x6015, 0x1000), PhFtdiChip::FT230X);
  EXPECT_EQ(phFtdiChipFor(0x1234, 0x0700), PhFtdiChip::Unknown);
}

// ── Pins ───────────────────────────────────────────────────────────────────

// The labels are the ones printed on the breakout, because that is what the
// person wiring it is reading while they pick a pin.
TEST(PhantomFtdiTest, APinIsNamedTheWayTheBoardIsSilkscreened) {
  EXPECT_EQ(phFtdiPinLabel(phFtdiPin(0, 0)), "AD0");
  EXPECT_EQ(phFtdiPinLabel(phFtdiPin(0, 7)), "AD7");
  EXPECT_EQ(phFtdiPinLabel(phFtdiPin(0, 8)), "AC0");
  EXPECT_EQ(phFtdiPinLabel(phFtdiPin(1, 11)), "BC3");
  EXPECT_EQ(phFtdiPinLabel(phFtdiPin(3, 5)), "DD5");

  EXPECT_EQ(phFtdiChannelOf(phFtdiPin(2, 9)), 2);
  EXPECT_EQ(phFtdiBitOf(phFtdiPin(2, 9)), 9);
}

TEST(PhantomFtdiTest, TheBoardMapOffersOnlyPinsThePartBringsOut) {
  const PhBoardInfo single = phFtdiBoardInfo(PhFtdiChip::FT232H, "");
  EXPECT_EQ(single.pins.size(), 16u); // one channel, both bytes
  EXPECT_EQ(single.model, std::string("FT232H"));

  const PhBoardInfo dual = phFtdiBoardInfo(PhFtdiChip::FT2232H, "");
  EXPECT_EQ(dual.pins.size(), 32u); // two channels, both bytes each

  // Four channels, but the pin budget went to channels: no high byte anywhere.
  const PhBoardInfo quad = phFtdiBoardInfo(PhFtdiChip::FT4232H, "");
  EXPECT_EQ(quad.pins.size(), 32u);
  EXPECT_TRUE(std::none_of(quad.pins.begin(), quad.pins.end(),
                           [](const PhPinInfo &pin) {
                             return pin.label.size() > 1 && pin.label[1] == 'C';
                           }));

  // Asynchronous bit-bang reaches the low byte only, so that is all that is
  // offered -- an FT232R has no MPSSE to drive the rest with.
  const PhBoardInfo bitbang = phFtdiBoardInfo(PhFtdiChip::FT232R, "");
  EXPECT_EQ(bitbang.pins.size(), 8u);

  // Nothing here has a PWM generator, and the editor is told so rather than
  // offering a pin that will refuse.
  EXPECT_TRUE(
      std::none_of(single.pins.begin(), single.pins.end(),
                   [](const PhPinInfo &pin) { return pin.supportsPwm; }));
}

TEST(PhantomFtdiTest, TheModelIsWhatTheUserCanReadOffThePart) {
  const PhBoardInfo board =
      phFtdiBoardInfo(PhFtdiChip::FT232H, "C232HM (FT9A2B)");
  EXPECT_EQ(board.model, std::string("C232HM (FT9A2B)"));
}

// ── Naming a device ────────────────────────────────────────────────────────

TEST(PhantomFtdiTest, ADeviceAnswersToAnyNameItCanBeReadBy) {
  PhFtdiDeviceInfo device;
  device.vendorId = 0x0403;
  device.productId = 0x6014;
  device.serial = "FT9A2B";
  device.description = "UM232H";
  device.busNumber = 1;
  device.address = 7;

  EXPECT_TRUE(phFtdiMatches(device, ""));       // no preference
  EXPECT_TRUE(phFtdiMatches(device, "FT9A2B")); // serial
  EXPECT_TRUE(phFtdiMatches(device, "UM232H")); // product string
  EXPECT_TRUE(phFtdiMatches(device, "0403:6014"));
  EXPECT_FALSE(phFtdiMatches(device, "0403:6010"));
  EXPECT_FALSE(phFtdiMatches(device, "FT9A2C"));

  EXPECT_EQ(device.id(), std::string("FT9A2B"));
}

// Parts programmed without a serial still have to be nameable, and the only
// thing left is where they are plugged in.
TEST(PhantomFtdiTest, ADeviceWithNoSerialIsNamedByWhereItIsPluggedIn) {
  PhFtdiDeviceInfo device;
  device.busNumber = 1;
  device.address = 7;
  EXPECT_EQ(device.id(), std::string("usb:1:7"));
  EXPECT_TRUE(phFtdiMatches(device, "usb:1:7"));
}

TEST(PhantomFtdiTest, AUsbIdIsOnlyAUsbIdWhenItIsShapedLikeOne) {
  int vendorId = 0;
  int productId = 0;
  EXPECT_TRUE(phFtdiParseUsbId("0403:6014", vendorId, productId));
  EXPECT_EQ(vendorId, 0x0403);
  EXPECT_EQ(productId, 0x6014);
  EXPECT_FALSE(phFtdiParseUsbId("FT9A2B", vendorId, productId));
  EXPECT_FALSE(phFtdiParseUsbId("0403", vendorId, productId));
  EXPECT_FALSE(phFtdiParseUsbId("0403:6014:1", vendorId, productId));
}

// ── With whatever is attached ──────────────────────────────────────────────

// A machine with no FTDI device is the normal case for a build machine, and it
// has to be a quiet answer rather than a failure: the provider is registered
// either way, and simply offers no pins.
TEST(PhantomFtdiTest, AMachineWithNoDeviceOffersNoPins) {
  PhFtdiProvider provider;
  EXPECT_EQ(provider.name(), std::string("ftdi"));

  const std::vector<PhFtdiDeviceInfo> devices = provider.devices();
  if (devices.empty()) {
    EXPECT_TRUE(provider.board().pins.empty());
    GTEST_SKIP() << "no FTDI device attached";
  }

  for (const PhFtdiDeviceInfo &device : devices)
    std::printf("  %s %04x:%04x '%s'\n", phFtdiChipInfo(device.chip).name,
                device.vendorId, device.productId, device.id().c_str());

  // What is attached should produce the map its part calls for -- the map
  // itself is checked above, so this only ties the two together.
  const PhFtdiDeviceInfo selected = provider.selectedDevice();
  EXPECT_NE(selected.chip, PhFtdiChip::Unknown);
  EXPECT_EQ(provider.board().pins.size(),
            phFtdiBoardInfo(selected.chip, "").pins.size());
}

// Enumeration opens each device briefly, so asking twice has to be harmless --
// the editor's pin dropdown would otherwise fight whatever a scene is driving.
TEST(PhantomFtdiTest, AskingWhatIsAttachedTwiceGivesTheSameAnswer) {
  PhFtdiProvider provider;
  const size_t first = provider.devices().size();
  provider.rescan();
  EXPECT_EQ(provider.devices().size(), first);
}

// Needs a person: plug in an FT232H (or any MPSSE part), tie AD1 to AD2, and
// run with --gtest_also_run_disabled_tests. AD1 is MOSI and AD2 is MISO, so a
// loopback proves the whole path -- USB, the engine, the clock and both pins.
TEST(PhantomFtdiTest, DISABLED_LoopBackSpiThroughARealCable) {
  PhFtdiProvider provider;
  ASSERT_FALSE(provider.devices().empty()) << "plug in an FTDI device";

  PhSpiConfig config;
  config.speedHz = 1000000;
  auto bus = provider.openSpi(config);
  ASSERT_TRUE(bus) << "channel A has no MPSSE, or the device is in use";

  const std::string sent = "\x01\x23\x45\x67";
  std::string received;
  ASSERT_TRUE(bus->transfer(sent, received));
  EXPECT_EQ(received, sent) << "tie AD1 (MOSI) to AD2 (MISO)";
}
