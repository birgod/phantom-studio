#include "PhFtdiDevice.hpp"

#include "PhFtdiFake.hpp"

#include <memory>

#include <gtest/gtest.h>

namespace {

using B = std::initializer_list<int>;

struct Rig {
  PhFtdiFakeIo *chip = nullptr;
  std::unique_ptr<PhFtdiDevice> device;

  explicit Rig(PhFtdiChip type, int channel = 0) {
    auto io = std::make_unique<PhFtdiFakeIo>();
    chip = io.get();
    device = std::make_unique<PhFtdiDevice>(std::move(io), type, channel);
  }

  bool open() {
    const bool ok = device->open();
    chip->written.clear(); // the setup is checked separately
    return ok;
  }

  bool sent(B bytes) const {
    return chip->written.find(phFtdiBytes(bytes)) != std::string::npos;
  }
  size_t at(B bytes) const { return chip->written.find(phFtdiBytes(bytes)); }
};

} // namespace

// ── Bringing a channel up ──────────────────────────────────────────────────

TEST(PhFtdiDeviceTest, ItProvesTheCommandEngineIsThereBeforeUsingIt) {
  Rig rig(PhFtdiChip::FT232H);
  ASSERT_TRUE(rig.device->open());
  EXPECT_TRUE(rig.device->usesMpsse());
  // 0xAB is not an opcode: the engine answers 0xFA plus the byte it rejected,
  // which is the only evidence that the stream is in step.
  EXPECT_NE(rig.chip->written.find(phFtdiBytes({0xAB})), std::string::npos);
}

TEST(PhFtdiDeviceTest, AChannelThatNeverAnswersIsNotOpened) {
  Rig rig(PhFtdiChip::FT232H);
  rig.chip->answerSyncProbe = false;
  EXPECT_FALSE(rig.device->open());
}

// ⚠️ The H parts power up with a divide-by-5 prescaler for compatibility with
// the 12 MHz parts. Leaving it on does not fail -- every bus just runs five
// times slower than it was asked to, which reads as a hardware problem.
TEST(PhFtdiDeviceTest, TheHighSpeedPrescalerIsSwitchedOffOnlyWhereItExists) {
  Rig fast(PhFtdiChip::FT232H);
  ASSERT_TRUE(fast.device->open());
  EXPECT_NE(fast.chip->written.find(phFtdiBytes({0x8A})), std::string::npos);

  Rig slow(PhFtdiChip::FT2232D);
  ASSERT_TRUE(slow.device->open());
  EXPECT_EQ(slow.chip->written.find(phFtdiBytes({0x8A})), std::string::npos);
}

TEST(PhFtdiDeviceTest, AChannelWithoutAnEngineRunsBitBangInstead) {
  Rig rig(PhFtdiChip::FT232R);
  ASSERT_TRUE(rig.device->open());
  EXPECT_FALSE(rig.device->usesMpsse());
  ASSERT_EQ(rig.chip->bitModes.size(), 1u);
  EXPECT_EQ(rig.chip->bitModes[0].mode, PhFtdiBitMode::Bitbang);
}

// The FT4232H has an engine on A and B only; C and D are UART channels.
TEST(PhFtdiDeviceTest, OnlyTheChannelsThatHaveAnEngineUseOne) {
  Rig b(PhFtdiChip::FT4232H, 1);
  ASSERT_TRUE(b.device->open());
  EXPECT_TRUE(b.device->usesMpsse());

  Rig c(PhFtdiChip::FT4232H, 2);
  ASSERT_TRUE(c.device->open());
  EXPECT_FALSE(c.device->usesMpsse());
}

// ── GPIO ───────────────────────────────────────────────────────────────────

TEST(PhFtdiDeviceTest, APinIsDrivenThroughItsByteRegister) {
  Rig rig(PhFtdiChip::FT232H);
  ASSERT_TRUE(rig.open());

  PhGpioConfig config;
  config.direction = PhPinDirection::Output;
  config.initialLevel = true;
  ASSERT_TRUE(rig.device->claimGpio(5, config));
  // set-low-byte, value, direction: AD5 alone is an output, and it is high.
  EXPECT_TRUE(rig.sent({0x80, 0x20, 0x20}));

  rig.chip->written.clear();
  ASSERT_TRUE(rig.device->writeGpio(5, false));
  EXPECT_TRUE(rig.sent({0x80, 0x00, 0x20}));
}

TEST(PhFtdiDeviceTest, TheHighByteIsAddressedByItsOwnCommand) {
  Rig rig(PhFtdiChip::FT232H);
  ASSERT_TRUE(rig.open());

  PhGpioConfig config;
  config.direction = PhPinDirection::Output;
  config.initialLevel = true;
  ASSERT_TRUE(rig.device->claimGpio(9, config)); // AC1
  EXPECT_TRUE(rig.sent({0x82, 0x02, 0x02}));
}

TEST(PhFtdiDeviceTest, APartWithoutAHighByteHasNoPinsThere) {
  Rig rig(PhFtdiChip::FT4232H); // four channels, eight pins each
  ASSERT_TRUE(rig.open());
  PhGpioConfig config;
  EXPECT_TRUE(rig.device->claimGpio(7, config));
  EXPECT_FALSE(rig.device->claimGpio(8, config));
}

TEST(PhFtdiDeviceTest, ReleasingAPinLetsItGoBackToBeingAnInput) {
  Rig rig(PhFtdiChip::FT232H);
  ASSERT_TRUE(rig.open());

  PhGpioConfig config;
  config.direction = PhPinDirection::Output;
  config.initialLevel = true;
  ASSERT_TRUE(rig.device->claimGpio(5, config));
  EXPECT_FALSE(rig.device->claimGpio(5, config)); // held

  rig.chip->written.clear();
  rig.device->releaseGpio(5);
  // A latched output outlives the scene that set it; the pin is let go, not
  // left driving.
  EXPECT_TRUE(rig.sent({0x80, 0x00, 0x00}));
  EXPECT_TRUE(rig.device->claimGpio(5, config));
}

TEST(PhFtdiDeviceTest, AnInputIsSampledThroughTheEngine) {
  Rig rig(PhFtdiChip::FT232H);
  ASSERT_TRUE(rig.open());

  PhGpioConfig config;
  config.direction = PhPinDirection::Input;
  ASSERT_TRUE(rig.device->claimGpio(6, config));

  rig.chip->pending = phFtdiBytes({0x40});
  bool level = false;
  ASSERT_TRUE(rig.device->readGpio(6, level));
  EXPECT_TRUE(level);
  EXPECT_TRUE(rig.sent({0x81, 0x87})); // read low byte, answer now
}

TEST(PhFtdiDeviceTest, BitBangSamplesThePinsDirectly) {
  Rig rig(PhFtdiChip::FT232R);
  ASSERT_TRUE(rig.open());

  PhGpioConfig config;
  config.direction = PhPinDirection::Input;
  ASSERT_TRUE(rig.device->claimGpio(3, config));

  rig.chip->pins = 0x08;
  bool level = false;
  ASSERT_TRUE(rig.device->readGpio(3, level));
  EXPECT_TRUE(level);
}

// ── SPI ────────────────────────────────────────────────────────────────────

TEST(PhFtdiDeviceTest, TheClockEdgeFollowsTheSpiMode) {
  Rig zero(PhFtdiChip::FT232H);
  ASSERT_TRUE(zero.open());
  PhSpiConfig config;
  config.mode = 0;
  config.speedHz = 1000000;
  ASSERT_TRUE(zero.device->claimSpi(config));
  // 60 MHz / (2 * 1 MHz) - 1
  EXPECT_TRUE(zero.sent({0x86, 0x1D, 0x00}));

  std::string rx;
  zero.chip->pending = phFtdiBytes({0x5A});
  zero.chip->written.clear();
  ASSERT_TRUE(zero.device->spiTransfer(0, phFtdiBytes({0x9F}), rx));
  EXPECT_EQ(rx, phFtdiBytes({0x5A}));
  EXPECT_TRUE(zero.sent({0x31, 0x00, 0x00, 0x9F, 0x87}));

  Rig two(PhFtdiChip::FT232H);
  ASSERT_TRUE(two.open());
  config.mode = 2;
  ASSERT_TRUE(two.device->claimSpi(config));
  std::string other;
  two.chip->pending = phFtdiBytes({0x00});
  two.chip->written.clear();
  ASSERT_TRUE(two.device->spiTransfer(0, phFtdiBytes({0x9F}), other));
  EXPECT_TRUE(two.sent({0x34, 0x00, 0x00, 0x9F, 0x87}));
}

TEST(PhFtdiDeviceTest, ChipSelectFallsBeforeTheTransferAndRisesAfter) {
  Rig rig(PhFtdiChip::FT232H);
  ASSERT_TRUE(rig.open());
  PhSpiConfig config;
  config.speedHz = 1000000;
  ASSERT_TRUE(rig.device->claimSpi(config));

  rig.chip->written.clear();
  rig.chip->pending = phFtdiBytes({0x00});
  std::string rx;
  ASSERT_TRUE(rig.device->spiTransfer(0, phFtdiBytes({0x9F}), rx));

  // AD3 low (0x0B directions, CS bit clear), the byte, then AD3 high again.
  const size_t assert_ = rig.at({0x80, 0x00, 0x0B});
  const size_t clock = rig.at({0x31});
  const size_t release = rig.at({0x80, 0x08, 0x0B});
  ASSERT_NE(assert_, std::string::npos);
  ASSERT_NE(clock, std::string::npos);
  ASSERT_NE(release, std::string::npos);
  EXPECT_LT(assert_, clock);
  EXPECT_LT(clock, release);
}

// ⚠️ CPHA=1 samples half a bit-time from the edge the MPSSE clocks whole bytes
// on. Saying no is the honest answer: the alternative reads shifted by a bit,
// which looks like noise on the wire rather than like a wrong mode.
TEST(PhFtdiDeviceTest, TheModesTheEngineCannotExpressAreRefused) {
  Rig rig(PhFtdiChip::FT232H);
  ASSERT_TRUE(rig.open());
  PhSpiConfig config;
  for (int mode : {1, 3}) {
    config.mode = mode;
    EXPECT_FALSE(rig.device->claimSpi(config)) << "mode " << mode;
  }
}

TEST(PhFtdiDeviceTest, SeveralChipSelectsShareOneBus) {
  Rig rig(PhFtdiChip::FT232H);
  ASSERT_TRUE(rig.open());
  PhSpiConfig first;
  first.speedHz = 1000000;
  PhSpiConfig second = first;
  second.cs = 1;
  ASSERT_TRUE(rig.device->claimSpi(first));
  ASSERT_TRUE(rig.device->claimSpi(second));
  EXPECT_FALSE(rig.device->claimSpi(second)); // that one is taken

  // The signal pins belong to the bus, so one select going away does not free
  // them -- but AD4 comes back.
  rig.device->releaseSpi(1);
  PhGpioConfig gpio;
  EXPECT_TRUE(rig.device->claimGpio(4, gpio));
  EXPECT_FALSE(rig.device->claimGpio(0, gpio)); // still the clock
}

// The header device keeps pins and buses exclusive separately and cannot know
// they are the same three pins of the same byte register. This is the only
// place that overlap is caught.
TEST(PhFtdiDeviceTest, ABusAndAGpioLineCannotHoldTheSamePin) {
  Rig rig(PhFtdiChip::FT232H);
  ASSERT_TRUE(rig.open());

  PhGpioConfig gpio;
  gpio.direction = PhPinDirection::Output;
  ASSERT_TRUE(rig.device->claimGpio(1, gpio)); // AD1 is also MOSI

  PhSpiConfig spi;
  spi.speedHz = 1000000;
  EXPECT_FALSE(rig.device->claimSpi(spi));

  rig.device->releaseGpio(1);
  ASSERT_TRUE(rig.device->claimSpi(spi));
  EXPECT_FALSE(rig.device->claimGpio(1, gpio));
}

// ── I2C ────────────────────────────────────────────────────────────────────

// Three-phase clocking and open-drain output are both H-series features, and
// I2C needs both. A part that cannot do it says so rather than clocking
// something that looks like I2C and is not.
TEST(PhFtdiDeviceTest, I2cIsRefusedOnPartsThatCannotHoldTheBus) {
  Rig rig(PhFtdiChip::FT2232D);
  ASSERT_TRUE(rig.open());
  PhI2cConfig config;
  EXPECT_FALSE(rig.device->claimI2c(config));
}

TEST(PhFtdiDeviceTest, TheBusIsSetUpThreePhaseAndOpenDrain) {
  Rig rig(PhFtdiChip::FT232H);
  ASSERT_TRUE(rig.open());
  PhI2cConfig config;
  config.speedHz = 100000;
  ASSERT_TRUE(rig.device->claimI2c(config));

  EXPECT_TRUE(rig.sent({0x8C}));             // three-phase data clocking
  EXPECT_TRUE(rig.sent({0x9E, 0x07, 0x00})); // AD0..AD2 drive only a zero
  // ⚠️ Three phases per bit means the line runs at 2/3 of nominal, so 100 kHz
  // is asked for as 150 kHz: 60 MHz / (2 * 150 kHz) - 1 = 199.
  EXPECT_TRUE(rig.sent({0x86, 0xC7, 0x00}));
}

TEST(PhFtdiDeviceTest, AWriteCarriesTheAddressShiftedAndChecksEveryAck) {
  Rig rig(PhFtdiChip::FT232H);
  ASSERT_TRUE(rig.open());
  PhI2cConfig config;
  ASSERT_TRUE(rig.device->claimI2c(config));

  rig.chip->written.clear();
  rig.chip->pending = phFtdiBytes({0x00, 0x00}); // both acknowledged
  std::string rx;
  ASSERT_TRUE(rig.device->i2cTransfer(0x50, phFtdiBytes({0x1F}), rx, 0));

  EXPECT_TRUE(rig.sent({0x11, 0x00, 0x00, 0xA0})); // 0x50 << 1, writing
  EXPECT_TRUE(rig.sent({0x11, 0x00, 0x00, 0x1F}));
  EXPECT_TRUE(rig.sent({0x22, 0x00})); // clock the acknowledge bit back in
}

TEST(PhFtdiDeviceTest, ADeviceThatDoesNotAnswerFailsAndTheBusIsLetGo) {
  Rig rig(PhFtdiChip::FT232H);
  ASSERT_TRUE(rig.open());
  PhI2cConfig config;
  ASSERT_TRUE(rig.device->claimI2c(config));

  rig.chip->written.clear();
  rig.chip->pending = phFtdiBytes({0x01, 0x00}); // address not acknowledged
  std::string rx;
  EXPECT_FALSE(rig.device->i2cTransfer(0x50, phFtdiBytes({0x1F}), rx, 0));
  EXPECT_TRUE(rx.empty());
  // SDA released while SCL is high: a failed transfer still has to end.
  EXPECT_TRUE(rig.sent({0x80, 0x03, 0x03}));
}

// ⚠️ The last byte read is answered with a NAK. Acknowledging it instead
// leaves the slave driving SDA into the stop condition, and the next transfer
// starts on a bus that is already low.
TEST(PhFtdiDeviceTest, TheLastByteReadIsRefusedSoTheSlaveLetsGo) {
  Rig rig(PhFtdiChip::FT232H);
  ASSERT_TRUE(rig.open());
  PhI2cConfig config;
  ASSERT_TRUE(rig.device->claimI2c(config));

  rig.chip->written.clear();
  rig.chip->pending = phFtdiBytes({0x00, 0xDE, 0xAD});
  std::string rx;
  ASSERT_TRUE(rig.device->i2cTransfer(0x50, {}, rx, 2));
  EXPECT_EQ(rx, phFtdiBytes({0xDE, 0xAD}));

  EXPECT_TRUE(rig.sent({0x11, 0x00, 0x00, 0xA1})); // 0x50 << 1 | 1, reading
  EXPECT_TRUE(rig.sent({0x13, 0x00, 0x00}));       // acknowledged
  EXPECT_TRUE(rig.sent({0x13, 0x00, 0x80}));       // and the last one refused
}

TEST(PhFtdiDeviceTest, AReadAfterAWriteRestartsWithoutLettingTheBusGo) {
  Rig rig(PhFtdiChip::FT232H);
  ASSERT_TRUE(rig.open());
  PhI2cConfig config;
  ASSERT_TRUE(rig.device->claimI2c(config));

  rig.chip->written.clear();
  rig.chip->pending = phFtdiBytes({0x00, 0x00}); // the write phase's two acks
  std::string rx;
  // The read phase is a second round trip, so its answer is queued behind.
  rig.chip->pending += phFtdiBytes({0x00, 0x42});
  ASSERT_TRUE(rig.device->i2cTransfer(0x50, phFtdiBytes({0x10}), rx, 1));
  EXPECT_EQ(rx, phFtdiBytes({0x42}));

  const size_t write = rig.at({0x11, 0x00, 0x00, 0xA0});
  const size_t read = rig.at({0x11, 0x00, 0x00, 0xA1});
  ASSERT_NE(write, std::string::npos);
  ASSERT_NE(read, std::string::npos);
  EXPECT_LT(write, read);
}

TEST(PhFtdiDeviceTest, I2cAndSpiCannotRunOnOneChannelAtOnce) {
  Rig rig(PhFtdiChip::FT232H);
  ASSERT_TRUE(rig.open());
  PhI2cConfig i2c;
  PhSpiConfig spi;
  spi.speedHz = 1000000;

  ASSERT_TRUE(rig.device->claimI2c(i2c));
  EXPECT_FALSE(rig.device->claimSpi(spi));
  rig.device->releaseI2c();
  EXPECT_TRUE(rig.device->claimSpi(spi));
}
