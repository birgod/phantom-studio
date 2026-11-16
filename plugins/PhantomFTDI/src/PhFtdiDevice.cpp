#include "PhFtdiDevice.hpp"

#include <core/PhLog.hpp>

#include <algorithm>
#include <chrono>
#include <thread>

namespace {

// MPSSE opcodes (FTDI AN_108). Named rather than inlined because the edge a
// command clocks on is the whole difference between an SPI mode that works and
// one that reads shifted by a bit.
constexpr int kWriteBytesFalling = 0x11;
constexpr int kWriteBitsFalling = 0x13;
constexpr int kReadBytesRising = 0x20;
constexpr int kReadBitsRising = 0x22;
constexpr int kDuplexOutFalling = 0x31; // out on -ve, in on +ve  (SPI mode 0)
constexpr int kDuplexOutRising = 0x34;  // out on +ve, in on -ve  (SPI mode 2)
constexpr int kSetLowByte = 0x80;
constexpr int kReadLowByte = 0x81;
constexpr int kSetHighByte = 0x82;
constexpr int kReadHighByte = 0x83;
constexpr int kLoopbackOff = 0x85;
constexpr int kClockDivisor = 0x86;
constexpr int kSendImmediate = 0x87;
constexpr int kDivideByFiveOff = 0x8A;
constexpr int kThreePhaseOn = 0x8C;
constexpr int kThreePhaseOff = 0x8D;
constexpr int kAdaptiveOff = 0x97;
constexpr int kDriveOnlyZero = 0x9E;
constexpr int kBadCommand = 0xFA;
constexpr int kSyncProbe = 0xAB; // not an opcode, which is the point

// One MPSSE command can carry 65536 bytes, but a shorter run keeps a failed
// transfer from waiting on a buffer that will never fill.
constexpr size_t kMaxTransferChunk = 4096;

void put(std::string &commands, std::initializer_list<int> bytes) {
  for (int byte : bytes)
    commands.push_back(static_cast<char>(byte & 0xFF));
}

unsigned char byteAt(const std::string &data, size_t index) {
  return static_cast<unsigned char>(data[index]);
}

} // namespace

PhFtdiDevice::PhFtdiDevice(std::unique_ptr<PhFtdiIo> io, PhFtdiChip chip,
                           int channel)
    : _io(std::move(io)), _info(phFtdiChipInfo(chip)), _channel(channel) {}

PhFtdiDevice::~PhFtdiDevice() = default;

bool PhFtdiDevice::open() {
  std::lock_guard<std::mutex> lock(_mutex);
  if (_opened)
    return true;
  if (!_io)
    return false;

  _mpsse = _channel < _info.mpsseChannels;
  if (!_mpsse) {
    // Every pin an input until something claims it: a channel that opens
    // driving is a channel that fights whatever else is on the wire.
    if (!_io->setBitMode(0, PhFtdiBitMode::Bitbang)) {
      PH_LOG_WARN("ftdi: cannot enter bit-bang on channel {}: {}", _channel,
                  _io->lastError());
      return false;
    }
    _opened = true;
    return true;
  }

  if (!_io->setBitMode(0, PhFtdiBitMode::Reset) ||
      !_io->setBitMode(0, PhFtdiBitMode::Mpsse)) {
    PH_LOG_WARN("ftdi: cannot enter MPSSE on channel {}: {}", _channel,
                _io->lastError());
    return false;
  }
  // The engine needs a moment after the mode change before it answers.
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  _io->flush();

  if (!syncMpsseLocked() || !configureMpsseLocked())
    return false;
  _opened = true;
  return true;
}

bool PhFtdiDevice::syncMpsseLocked() {
  // Hand the engine something that is deliberately not an opcode: it answers
  // 0xFA followed by the byte it could not run. Any other answer means the
  // stream is out of step -- typically a previous session's reply still in the
  // buffer -- so drain it and ask again rather than running commands into a
  // shifted stream.
  for (int attempt = 0; attempt < 2; ++attempt) {
    std::string probe;
    put(probe, {kSyncProbe});
    if (!_io->write(probe))
      return false;
    std::string answer;
    if (_io->read(answer, 2) && byteAt(answer, 0) == kBadCommand &&
        byteAt(answer, 1) == kSyncProbe)
      return true;
    _io->flush();
  }
  PH_LOG_WARN("ftdi: channel {} did not answer the MPSSE sync probe", _channel);
  return false;
}

bool PhFtdiDevice::configureMpsseLocked() {
  std::string setup;
  // ⚠️ The H parts come up with a divide-by-5 prescaler on for compatibility
  // with the 12 MHz parts; leaving it on makes every clock five times slower
  // than asked, which looks like a working bus running at the wrong speed.
  if (_info.highSpeed)
    put(setup, {kDivideByFiveOff});
  put(setup, {kAdaptiveOff, kThreePhaseOff, kLoopbackOff});
  if (!_io->write(setup))
    return false;

  _direction[0] = _direction[1] = 0;
  _value[0] = _value[1] = 0;
  return pushPortLocked();
}

bool PhFtdiDevice::setClockLocked(int hz, bool threePhase) {
  const long long base = _info.highSpeed ? 60000000LL : 12000000LL;
  // ⚠️ Three-phase clocking spends three half-periods on a bit instead of two,
  // so the line ends up at 2/3 of the nominal rate. Ask for 3/2 of what the
  // caller wanted and the bus lands where they asked.
  long long target = threePhase ? static_cast<long long>(hz) * 3 / 2 : hz;
  if (target <= 0)
    target = 100000;
  long long divisor = base / (2 * target) - 1;
  divisor = std::clamp<long long>(divisor, 0, 0xFFFF);

  std::string commands;
  put(commands, {kClockDivisor, static_cast<int>(divisor & 0xFF),
                 static_cast<int>((divisor >> 8) & 0xFF)});
  return _io->write(commands);
}

std::string PhFtdiDevice::portCommandLocked() const {
  std::string commands;
  put(commands, {kSetLowByte, _value[0], _direction[0]});
  if (_info.bitsPerChannel > 8)
    put(commands, {kSetHighByte, _value[1], _direction[1]});
  return commands;
}

bool PhFtdiDevice::pushPortLocked() {
  if (_mpsse)
    return _io->write(portCommandLocked());
  // In bit-bang the direction register travels with the mode and the values
  // travel as data -- there is no command engine to carry either.
  if (!_io->setBitMode(_direction[0], PhFtdiBitMode::Bitbang))
    return false;
  return _io->write(std::string(1, static_cast<char>(_value[0])));
}

// ── GPIO ───────────────────────────────────────────────────────────────────

bool PhFtdiDevice::claimGpio(int bit, const PhGpioConfig &config) {
  std::lock_guard<std::mutex> lock(_mutex);
  if (!_opened)
    return false;
  if (bit < 0 || bit >= _info.bitsPerChannel) {
    PH_LOG_WARN("ftdi: {} has no pin {} on channel {}", _info.name, bit,
                _channel);
    return false;
  }
  const std::uint16_t mask = static_cast<std::uint16_t>(1u << bit);
  if (_claimedGpio & mask)
    return false;
  if (_reserved & mask) {
    // The header device keeps pins and buses exclusive separately and cannot
    // see that they are the same silicon, so this is where the overlap is
    // caught.
    PH_LOG_WARN("ftdi: pin {} is clocked by a bus on channel {}", bit,
                _channel);
    return false;
  }
  if (config.pull != PhPinPull::None || config.drive != PhPinDrive::PushPull)
    PH_LOG_WARN("ftdi: {} has no programmable bias or drive; pin {} is "
                "push-pull with whatever the board provides",
                _info.name, bit);

  const int index = bit / 8;
  const unsigned char bitMask = static_cast<unsigned char>(1u << (bit % 8));
  const unsigned char previousDirection = _direction[index];
  const unsigned char previousValue = _value[index];

  if (config.direction == PhPinDirection::Output) {
    _direction[index] |= bitMask;
    if (config.initialLevel)
      _value[index] |= bitMask;
    else
      _value[index] &= static_cast<unsigned char>(~bitMask);
  } else {
    _direction[index] &= static_cast<unsigned char>(~bitMask);
    _value[index] &= static_cast<unsigned char>(~bitMask);
  }

  if (!pushPortLocked()) {
    _direction[index] = previousDirection;
    _value[index] = previousValue;
    return false;
  }
  _claimedGpio |= mask;
  return true;
}

void PhFtdiDevice::releaseGpio(int bit) {
  std::lock_guard<std::mutex> lock(_mutex);
  const std::uint16_t mask = static_cast<std::uint16_t>(1u << bit);
  if (!(_claimedGpio & mask))
    return;
  _claimedGpio &= static_cast<std::uint16_t>(~mask);

  // Back to an input: a latched output outlives the scene that set it, and the
  // next thing on that wire has no way to know.
  const int index = bit / 8;
  const unsigned char bitMask = static_cast<unsigned char>(1u << (bit % 8));
  _direction[index] &= static_cast<unsigned char>(~bitMask);
  _value[index] &= static_cast<unsigned char>(~bitMask);
  pushPortLocked();
}

bool PhFtdiDevice::writeGpio(int bit, bool level) {
  std::lock_guard<std::mutex> lock(_mutex);
  const std::uint16_t mask = static_cast<std::uint16_t>(1u << bit);
  if (!(_claimedGpio & mask))
    return false;
  const int index = bit / 8;
  const unsigned char bitMask = static_cast<unsigned char>(1u << (bit % 8));
  if (!(_direction[index] & bitMask))
    return false; // an input line has nothing to write
  if (level)
    _value[index] |= bitMask;
  else
    _value[index] &= static_cast<unsigned char>(~bitMask);
  return pushPortLocked();
}

bool PhFtdiDevice::readGpio(int bit, bool &level) {
  std::lock_guard<std::mutex> lock(_mutex);
  const std::uint16_t mask = static_cast<std::uint16_t>(1u << bit);
  if (!(_claimedGpio & mask))
    return false;
  const int index = bit / 8;
  const int shift = bit % 8;

  if (!_mpsse) {
    unsigned char pins = 0;
    if (!_io->readPins(pins))
      return false;
    level = ((pins >> shift) & 1) != 0;
    return true;
  }

  std::string commands;
  put(commands, {index == 0 ? kReadLowByte : kReadHighByte, kSendImmediate});
  if (!_io->write(commands))
    return false;
  std::string answer;
  if (!_io->read(answer, 1))
    return false;
  level = ((byteAt(answer, 0) >> shift) & 1) != 0;
  return true;
}

// ── SPI ────────────────────────────────────────────────────────────────────

bool PhFtdiDevice::claimSpi(const PhSpiConfig &config) {
  std::lock_guard<std::mutex> lock(_mutex);
  if (!_opened || !_mpsse) {
    PH_LOG_WARN("ftdi: SPI needs an MPSSE channel; {} channel {} has none",
                _info.name, _channel);
    return false;
  }
  if (config.cs < 0 || config.cs >= kPhFtdiSpiChipSelects) {
    PH_LOG_WARN("ftdi: chip select {} is outside AD3..AD7", config.cs);
    return false;
  }
  const int csBit = phFtdiSpiCsBit(config.cs);
  if (csBit >= _info.bitsPerChannel) {
    PH_LOG_WARN("ftdi: {} has no pin for chip select {}", _info.name,
                config.cs);
    return false;
  }
  // ⚠️ Modes 1 and 3 sample half a bit-time after the edge the MPSSE clocks
  // whole bytes on. Refusing is the honest answer: shifting by a bit produces
  // data that looks almost right.
  if (config.mode == 1 || config.mode == 3) {
    PH_LOG_WARN("ftdi: SPI mode {} is not expressible on the MPSSE (modes 0 "
                "and 2 only)",
                config.mode);
    return false;
  }
  if (_spi.contains(config.cs))
    return false;
  if (_i2c) {
    PH_LOG_WARN("ftdi: channel {} is running I2C on the same three pins",
                _channel);
    return false;
  }

  const std::uint16_t signals = static_cast<std::uint16_t>(
      (1u << kPhFtdiSckBit) | (1u << kPhFtdiMosiBit) | (1u << kPhFtdiMisoBit));
  const std::uint16_t csMask = static_cast<std::uint16_t>(1u << csBit);
  if ((_claimedGpio & (signals | csMask)) || (_reserved & csMask)) {
    PH_LOG_WARN("ftdi: SPI pins on channel {} are already in use", _channel);
    return false;
  }

  _direction[0] |= static_cast<unsigned char>(
      (1u << kPhFtdiSckBit) | (1u << kPhFtdiMosiBit) | (1u << csBit));
  _direction[0] &= static_cast<unsigned char>(~(1u << kPhFtdiMisoBit));
  _value[0] |= static_cast<unsigned char>(1u << csBit); // idle high
  _value[0] &= static_cast<unsigned char>(~(1u << kPhFtdiMosiBit));

  _spi[config.cs] = config;
  _reserved |= signals | csMask;
  _activeSpi = -1; // the clock and idle level are applied on first transfer
  if (applySpiSettingsLocked(config.cs) && pushPortLocked())
    return true;
  // A claim that failed must not keep the pins: nothing else would ever free
  // them, and the channel would look busy for as long as it stays open.
  releaseSpiLocked(config.cs);
  return false;
}

void PhFtdiDevice::releaseSpi(int cs) {
  std::lock_guard<std::mutex> lock(_mutex);
  releaseSpiLocked(cs);
}

void PhFtdiDevice::releaseSpiLocked(int cs) {
  const auto entry = _spi.find(cs);
  if (entry == _spi.end())
    return;
  _spi.erase(entry);
  if (_activeSpi == cs)
    _activeSpi = -1;

  const int csBit = phFtdiSpiCsBit(cs);
  _reserved &= static_cast<std::uint16_t>(~(1u << csBit));
  _direction[0] &= static_cast<unsigned char>(~(1u << csBit));
  _value[0] &= static_cast<unsigned char>(~(1u << csBit));

  // The three signal pins belong to the bus, not to one select, so they only
  // come free when the last select on this channel goes.
  if (_spi.empty()) {
    const unsigned char signals = static_cast<unsigned char>(
        (1u << kPhFtdiSckBit) | (1u << kPhFtdiMosiBit) |
        (1u << kPhFtdiMisoBit));
    _reserved &= static_cast<std::uint16_t>(~signals);
    _direction[0] &= static_cast<unsigned char>(~signals);
    _value[0] &= static_cast<unsigned char>(~signals);
  }
  pushPortLocked();
}

bool PhFtdiDevice::applySpiSettingsLocked(int cs) {
  const auto entry = _spi.find(cs);
  if (entry == _spi.end())
    return false;
  if (_activeSpi == cs)
    return true;
  if (!setClockLocked(entry->second.speedHz, false))
    return false;
  // CPOL: mode 2 idles the clock high. The value reaches the chip with the
  // chip-select push the transfer does next.
  if (entry->second.mode >= 2)
    _value[0] |= static_cast<unsigned char>(1u << kPhFtdiSckBit);
  else
    _value[0] &= static_cast<unsigned char>(~(1u << kPhFtdiSckBit));
  _activeSpi = cs;
  return true;
}

bool PhFtdiDevice::spiTransfer(int cs, const std::string &tx, std::string &rx) {
  std::lock_guard<std::mutex> lock(_mutex);
  rx.clear();
  const auto entry = _spi.find(cs);
  if (!_opened || !_mpsse || entry == _spi.end())
    return false;
  if (tx.empty())
    return true;
  if (!applySpiSettingsLocked(cs))
    return false;

  const int csBit = phFtdiSpiCsBit(cs);
  const unsigned char csMask = static_cast<unsigned char>(1u << csBit);
  const int opcode =
      entry->second.mode >= 2 ? kDuplexOutRising : kDuplexOutFalling;

  _value[0] &= static_cast<unsigned char>(~csMask); // assert
  bool ok = pushPortLocked();

  for (size_t offset = 0; ok && offset < tx.size();
       offset += kMaxTransferChunk) {
    const size_t length = std::min(kMaxTransferChunk, tx.size() - offset);
    std::string commands;
    put(commands, {opcode, static_cast<int>((length - 1) & 0xFF),
                   static_cast<int>(((length - 1) >> 8) & 0xFF)});
    commands.append(tx, offset, length);
    put(commands, {kSendImmediate});
    ok = _io->write(commands) && _io->read(rx, length);
  }

  _value[0] |= csMask; // release, even when the transfer failed
  if (!pushPortLocked())
    ok = false;
  if (!ok)
    rx.clear();
  return ok;
}

// ── I2C ────────────────────────────────────────────────────────────────────

void PhFtdiDevice::i2cLinesLocked(std::string &commands, bool scl, bool sda,
                                  int holds) {
  const unsigned char sclMask = static_cast<unsigned char>(1u << kPhFtdiSclBit);
  const unsigned char sdaMask =
      static_cast<unsigned char>(1u << kPhFtdiSdaOutBit);
  if (scl)
    _value[0] |= sclMask;
  else
    _value[0] &= static_cast<unsigned char>(~sclMask);
  if (sda)
    _value[0] |= sdaMask;
  else
    _value[0] &= static_cast<unsigned char>(~sdaMask);

  for (int hold = 0; hold < holds; ++hold)
    put(commands, {kSetLowByte, _value[0], _direction[0]});
}

void PhFtdiDevice::i2cStartLocked(std::string &commands) {
  i2cLinesLocked(commands, true, true, 4);  // both released
  i2cLinesLocked(commands, true, false, 4); // SDA falls while SCL is high
  i2cLinesLocked(commands, false, false, 4);
}

void PhFtdiDevice::i2cRepeatedStartLocked(std::string &commands) {
  // Back up to the idle pair before falling again; from a mid-byte state SDA
  // has to be released first or the "start" is just another data bit.
  i2cLinesLocked(commands, false, true, 4);
  i2cStartLocked(commands);
}

void PhFtdiDevice::i2cStopLocked(std::string &commands) {
  i2cLinesLocked(commands, false, false, 4);
  i2cLinesLocked(commands, true, false, 4);
  i2cLinesLocked(commands, true, true, 4); // SDA rises while SCL is high
}

bool PhFtdiDevice::claimI2c(const PhI2cConfig &config) {
  std::lock_guard<std::mutex> lock(_mutex);
  if (!_opened || !_mpsse) {
    PH_LOG_WARN("ftdi: I2C needs an MPSSE channel; {} channel {} has none",
                _info.name, _channel);
    return false;
  }
  // ⚠️ Three-phase clocking and "drive only on a zero" are both H-series
  // features, and I2C needs both: without the first SDA is not stable across
  // the whole high period, without the second a released line is driven high
  // into whatever else is pulling it down.
  if (!_info.highSpeed) {
    PH_LOG_WARN("ftdi: {} cannot do I2C (no three-phase clocking or open-drain "
                "output); an FT232H / FT2232H / FT4232H can",
                _info.name);
    return false;
  }
  if (_i2c)
    return false;
  if (!_spi.empty()) {
    PH_LOG_WARN("ftdi: channel {} is running SPI on the same three pins",
                _channel);
    return false;
  }

  const std::uint16_t mask = static_cast<std::uint16_t>(
      (1u << kPhFtdiSclBit) | (1u << kPhFtdiSdaOutBit) |
      (1u << kPhFtdiSdaInBit));
  if (_claimedGpio & mask) {
    PH_LOG_WARN("ftdi: I2C pins on channel {} are already in use", _channel);
    return false;
  }

  std::string setup;
  put(setup, {kThreePhaseOn});
  // SCL, SDA-out and SDA-in pull down and float up, which is what makes them
  // safe to tie together and to share with other masters.
  put(setup, {kDriveOnlyZero, 0x07, 0x00});
  if (!_io->write(setup) || !setClockLocked(config.speedHz, true))
    return false;

  // SDA-out stays an output the whole time: with drive-only-zero, writing a 1
  // *is* releasing the line, so the direction never has to change -- and the
  // MPSSE always reads on AD2, which is why the two SDA pins are tied.
  _direction[0] |= static_cast<unsigned char>((1u << kPhFtdiSclBit) |
                                              (1u << kPhFtdiSdaOutBit));
  _direction[0] &= static_cast<unsigned char>(~(1u << kPhFtdiSdaInBit));
  _value[0] |= static_cast<unsigned char>((1u << kPhFtdiSclBit) |
                                          (1u << kPhFtdiSdaOutBit));

  if (!pushPortLocked())
    return false;
  _i2c = config;
  _reserved |= mask;
  return true;
}

void PhFtdiDevice::releaseI2c() {
  std::lock_guard<std::mutex> lock(_mutex);
  if (!_i2c)
    return;
  _i2c.reset();

  const unsigned char mask = static_cast<unsigned char>(
      (1u << kPhFtdiSclBit) | (1u << kPhFtdiSdaOutBit) |
      (1u << kPhFtdiSdaInBit));
  _reserved &= static_cast<std::uint16_t>(~mask);
  _direction[0] &= static_cast<unsigned char>(~mask);
  _value[0] &= static_cast<unsigned char>(~mask);

  std::string commands;
  put(commands, {kThreePhaseOff, kDriveOnlyZero, 0x00, 0x00});
  _io->write(commands);
  pushPortLocked();
}

bool PhFtdiDevice::i2cTransfer(int address, const std::string &tx,
                               std::string &rx, size_t readLength) {
  std::lock_guard<std::mutex> lock(_mutex);
  rx.clear();
  if (!_opened || !_mpsse || !_i2c)
    return false;
  if (tx.empty() && readLength == 0)
    return true;
  if (readLength > kMaxTransferChunk) {
    PH_LOG_WARN("ftdi: I2C read of {} bytes is longer than one transfer",
                readLength);
    return false;
  }

  // Both phases are batched into one write and one read: an MPSSE round trip
  // costs a USB frame, and doing that per byte turns a 16-byte register dump
  // into 16 milliseconds.
  const auto acked = [](const std::string &answer, size_t index) {
    // FTDI's own sample (AN_411) reads the acknowledge bit back in bit 0.
    return (byteAt(answer, index) & 0x01) == 0;
  };
  const auto abort = [&] {
    std::string commands;
    i2cStopLocked(commands);
    _io->write(commands);
    rx.clear();
    return false;
  };

  if (!tx.empty()) {
    std::string commands;
    i2cStartLocked(commands);
    std::string bytes(1, static_cast<char>((address << 1) & 0xFE));
    bytes += tx;
    for (char value : bytes) {
      i2cLinesLocked(commands, false, true); // clock low, SDA free to be driven
      put(commands,
          {kWriteBytesFalling, 0x00, 0x00, static_cast<unsigned char>(value)});
      i2cLinesLocked(commands, false, true); // release so the slave can pull
      put(commands, {kReadBitsRising, 0x00});
    }
    put(commands, {kSendImmediate});

    std::string answer;
    if (!_io->write(commands) || !_io->read(answer, bytes.size()))
      return abort();
    for (size_t index = 0; index < bytes.size(); ++index) {
      if (!acked(answer, index)) {
        // Address NAK is "nobody there"; a data NAK is "not that many bytes".
        // Either way the bus has to be let go of.
        if (index == 0)
          PH_LOG_DEBUG("ftdi: no answer from i2c address 0x{:02x}", address);
        return abort();
      }
    }
  }

  if (readLength == 0) {
    std::string commands;
    i2cStopLocked(commands);
    return _io->write(commands);
  }

  std::string commands;
  if (tx.empty())
    i2cStartLocked(commands);
  else
    i2cRepeatedStartLocked(commands);

  i2cLinesLocked(commands, false, true);
  put(commands,
      {kWriteBytesFalling, 0x00, 0x00, ((address << 1) | 0x01) & 0xFF});
  i2cLinesLocked(commands, false, true);
  put(commands, {kReadBitsRising, 0x00});

  for (size_t index = 0; index < readLength; ++index) {
    i2cLinesLocked(commands, false, true); // released; the slave drives SDA
    put(commands, {kReadBytesRising, 0x00, 0x00});
    // ⚠️ The last byte is answered with a NAK, which is how the slave is told
    // to stop driving before the stop condition. Acknowledging it instead
    // leaves the slave holding SDA low and the stop unreadable.
    const bool last = index + 1 == readLength;
    put(commands, {kWriteBitsFalling, 0x00, last ? 0x80 : 0x00});
  }
  i2cStopLocked(commands);
  put(commands, {kSendImmediate});

  std::string answer;
  if (!_io->write(commands) || !_io->read(answer, readLength + 1))
    return abort();
  if (!acked(answer, 0)) {
    PH_LOG_DEBUG("ftdi: no answer from i2c address 0x{:02x} on read", address);
    rx.clear();
    return false;
  }
  rx.assign(answer, 1, readLength);
  return true;
}
