#include <device/pin/PhPinAccess.hpp>
#include <reflection/PhMeta.hpp>
#include <reflection/PhTypeChain.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include "PhFtdi.hpp"
#include "PhFtdiHeaderResource.hpp"
#include "PhFtdiIo.hpp"
#include "PhFtdiProvider.hpp"

#include <algorithm>
#include <cstdio>

#include <gtest/gtest.h>

// ── The part behind a USB id ───────────────────────────────────────────────

// 0x6010 is the one ambiguous id in the family, and the two parts behind it are
// not interchangeable: the H has three-phase clocking and a 60 MHz clock, the D
// has neither. libftdi tells them apart by bcdDevice and so does this.
TEST(PhantomFTDITest, TheOneAmbiguousUsbIdIsResolvedByRevision) {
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
TEST(PhantomFTDITest, APinIsNamedTheWayTheBoardIsSilkscreened) {
  EXPECT_EQ(phFtdiPinLabel(phFtdiPin(0, 0)), "AD0");
  EXPECT_EQ(phFtdiPinLabel(phFtdiPin(0, 7)), "AD7");
  EXPECT_EQ(phFtdiPinLabel(phFtdiPin(0, 8)), "AC0");
  EXPECT_EQ(phFtdiPinLabel(phFtdiPin(1, 11)), "BC3");
  EXPECT_EQ(phFtdiPinLabel(phFtdiPin(3, 5)), "DD5");

  EXPECT_EQ(phFtdiChannelOf(phFtdiPin(2, 9)), 2);
  EXPECT_EQ(phFtdiBitOf(phFtdiPin(2, 9)), 9);
}

TEST(PhantomFTDITest, TheBoardMapOffersOnlyPinsThePartBringsOut) {
  const std::vector<PhPinInfo> single = phFtdiPinMap(PhFtdiChip::FT232H);
  EXPECT_EQ(single.size(), 16u); // one channel, both bytes

  EXPECT_EQ(phFtdiPinMap(PhFtdiChip::FT2232H).size(), 32u); // two channels

  // Four channels, but the pin budget went to channels: no high byte anywhere.
  const std::vector<PhPinInfo> quad = phFtdiPinMap(PhFtdiChip::FT4232H);
  EXPECT_EQ(quad.size(), 32u);
  EXPECT_TRUE(std::none_of(quad.begin(), quad.end(), [](const PhPinInfo &pin) {
    return pin.label.size() > 1 && pin.label[1] == 'C';
  }));

  // Asynchronous bit-bang reaches the low byte only, so that is all that is
  // offered -- an FT232R has no MPSSE to drive the rest with.
  EXPECT_EQ(phFtdiPinMap(PhFtdiChip::FT232R).size(), 8u);

  // Nothing here has a PWM generator, and the editor is told so rather than
  // offering a pin that will refuse.
  EXPECT_TRUE(
      std::none_of(single.begin(), single.end(),
                   [](const PhPinInfo &pin) { return pin.supportsPwm; }));
}

TEST(PhantomFTDITest, ADeviceIsNamedByWhatTheUserCanReadOffThePart) {
  PhFtdiDeviceInfo part;
  part.chip = PhFtdiChip::FT232H;
  part.serial = "FT9A2B";
  part.description = "C232HM";

  EXPECT_EQ(part.id(), std::string("FT9A2B")); // what a scene stores
  EXPECT_EQ(phFtdiDeviceName(part), std::string("C232HM (FT9A2B)"));

  // Two identical cables are two devices, told apart by the only thing that
  // differs -- which is the whole reason a pin is named alongside a device.
  PhFtdiDeviceInfo other = part;
  other.serial = "FT9A2C";
  EXPECT_NE(other.id(), part.id());
  EXPECT_NE(phFtdiDeviceName(other), phFtdiDeviceName(part));
}

// ── Naming a device ────────────────────────────────────────────────────────

TEST(PhantomFTDITest, ADeviceAnswersToAnyNameItCanBeReadBy) {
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
TEST(PhantomFTDITest, ADeviceWithNoSerialIsNamedByWhereItIsPluggedIn) {
  PhFtdiDeviceInfo device;
  device.busNumber = 1;
  device.address = 7;
  EXPECT_EQ(device.id(), std::string("usb:1:7"));
  EXPECT_TRUE(phFtdiMatches(device, "usb:1:7"));
}

TEST(PhantomFTDITest, AUsbIdIsOnlyAUsbIdWhenItIsShapedLikeOne) {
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
// has to be a quiet answer rather than a failure: the device asset exists
// either way, and simply offers no pins.
TEST(PhantomFTDITest, AMachineWithNoDeviceOffersNoPins) {
  PhFtdiHeaderResource header;
  auto pins = header.findService<PhPinAccess>();
  ASSERT_TRUE(pins); // a pin header like any other

  auto provider = PhFtdiProvider::shared();
  const std::vector<PhFtdiDeviceInfo> devices = provider->devices();
  if (devices.empty()) {
    EXPECT_TRUE(pins->pins().empty());
    EXPECT_EQ(header.getDeviceListStr(), "");
    GTEST_SKIP() << "no FTDI device attached";
  }

  for (const PhFtdiDeviceInfo &device : devices)
    std::printf("  %s %04x:%04x '%s'\n", phFtdiChipInfo(device.chip).name,
                device.vendorId, device.productId, device.id().c_str());

  // Every attached part is offered, each with the map its own silicon calls
  // for -- the maps themselves are checked above, so this ties the two
  // together and says that nothing was collapsed into a single board.
  for (const PhFtdiDeviceInfo &device : devices) {
    EXPECT_NE(device.chip, PhFtdiChip::Unknown);
    header.setDevice(device.id());
    EXPECT_EQ(pins->pins().size(), phFtdiPinMap(device.chip).size());
  }
}

TEST(PhantomFTDITest, ACableIsANewPinHeaderAsset) {
  PhTypeInfo *type = PhTypeRegistry::getTypeByName("FtdiHeaderResource");
  ASSERT_NE(type, nullptr);
  EXPECT_EQ(type->getConstructorCount(), 1u);
  EXPECT_TRUE(
      PhTypeChain::derivesFrom("FtdiHeaderResource", "PinHeaderResource"));
  EXPECT_EQ(PhTypeChain::metadataString(type, PhMeta::Category), "Device");

  // Every device shares one view of the bus, so two assets on one cable open
  // its channels once.
  EXPECT_EQ(PhFtdiProvider::shared(), PhFtdiProvider::shared());
}

// Enumeration opens each device briefly, so asking twice has to be harmless --
// the editor's pin dropdown would otherwise fight whatever a scene is driving.
TEST(PhantomFTDITest, AskingWhatIsAttachedTwiceGivesTheSameAnswer) {
  PhFtdiProvider provider;
  const size_t first = provider.devices().size();
  provider.rescan();
  EXPECT_EQ(provider.devices().size(), first);
  EXPECT_TRUE(provider.pinMap("FT-not-attached").empty());
}

// Needs a person: plug in an FT232H (or any MPSSE part), tie AD1 to AD2, and
// run with --gtest_also_run_disabled_tests. AD1 is MOSI and AD2 is MISO, so a
// loopback proves the whole path -- USB, the engine, the clock and both pins.
TEST(PhantomFTDITest, DISABLED_LoopBackSpiThroughARealCable) {
  PhFtdiProvider provider;
  ASSERT_FALSE(provider.devices().empty()) << "plug in an FTDI device";

  PhSpiConfig config;
  config.speedHz = 1000000;
  auto bus = provider.openSpi(provider.devices().front().id(), config);
  ASSERT_TRUE(bus) << "channel A has no MPSSE, or the device is in use";

  const std::string sent = "\x01\x23\x45\x67";
  std::string received;
  ASSERT_TRUE(bus->transfer(sent, received));
  EXPECT_EQ(received, sent) << "tie AD1 (MOSI) to AD2 (MISO)";
}
