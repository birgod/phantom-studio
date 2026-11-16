#include "PhPn532.hpp"

#include <core/PhLog.hpp>
#include <serial/PhSerial.hpp>
#include <serial/PhSerialServer.hpp>
#include "PhIso14443a.hpp"

#include <mutex>
#include <thread>

namespace {

const std::string kPreamble("\x00\x00\xFF", 3);
const std::string kAck("\x00\x00\xFF\x00\xFF\x00", 6);
const std::string kNack("\x00\x00\xFF\xFF\x00\x00", 6);

constexpr char kHostToChip = '\xD4';
constexpr char kChipToHost = '\xD5';

constexpr uint8_t kCmdGetFirmwareVersion = 0x02;
constexpr uint8_t kCmdSamConfiguration = 0x14;
constexpr uint8_t kCmdInDataExchange = 0x40;
constexpr uint8_t kCmdInListPassiveTarget = 0x4A;
constexpr uint8_t kCmdInRelease = 0x52;

constexpr auto kAckTimeout = std::chrono::milliseconds(100);
constexpr auto kPollInterval = std::chrono::milliseconds(10);

std::string bytes(std::initializer_list<int> values) {
  std::string out;
  for (int value : values)
    out += static_cast<char>(value);
  return out;
}

unsigned char at(const std::string &s, size_t i) {
  return static_cast<unsigned char>(s[i]);
}

} // namespace

std::string phPn532BuildFrame(const std::string &payload) {
  const uint8_t length = static_cast<uint8_t>(payload.size());
  std::string frame;
  frame += '\x00'; // preamble
  frame += kPreamble;
  frame += static_cast<char>(length);
  frame += static_cast<char>((0x100 - length) & 0xFF); // length checksum
  frame += payload;
  int sum = 0;
  for (unsigned char byte : payload)
    sum += byte;
  frame += static_cast<char>((0x100 - (sum & 0xFF)) & 0xFF); // data checksum
  frame += '\x00';                                           // postamble
  return frame;
}

PhPn532FrameKind phPn532TakeFrame(std::string &buffer, std::string &payload) {
  for (;;) {
    const size_t start = buffer.find(kPreamble);
    if (start == std::string::npos) {
      // Keep the last two bytes: the opening may be split across reads.
      if (buffer.size() > 2)
        buffer.erase(0, buffer.size() - 2);
      return PhPn532FrameKind::None;
    }
    if (start > 0)
      buffer.erase(0, start);
    if (buffer.size() < 6)
      return PhPn532FrameKind::None;

    if (buffer.compare(0, 6, kAck) == 0) {
      buffer.erase(0, 6);
      return PhPn532FrameKind::Ack;
    }
    if (buffer.compare(0, 6, kNack) == 0) {
      buffer.erase(0, 6);
      return PhPn532FrameKind::Nack;
    }

    const uint8_t length = at(buffer, 3);
    const uint8_t lengthChecksum = at(buffer, 4);
    if (((length + lengthChecksum) & 0xFF) != 0) {
      // Not a frame; that 00 00 FF was noise or a torn read.
      buffer.erase(0, 1);
      continue;
    }
    // Preamble, length pair, payload, data checksum, postamble.
    const size_t total = 3 + 2 + length + 2;
    if (buffer.size() < total)
      return PhPn532FrameKind::None;

    const std::string body = buffer.substr(5, length);
    int sum = 0;
    for (unsigned char byte : body)
      sum += byte;
    if (((sum + at(buffer, 5 + length)) & 0xFF) != 0) {
      buffer.erase(0, 1);
      continue;
    }

    buffer.erase(0, total);
    payload = body;
    return PhPn532FrameKind::Data;
  }
}

// ── Serial transport ─────────────────────────────────────────────────────

struct PhSerialPn532Transport::Impl {
  PhSerialServer &server;
  std::string path;
  uint64_t subscription = 0;

  std::mutex mutex;
  std::string pending;

  Impl(PhSerialServer &s, std::string p) : server(s), path(std::move(p)) {}
};

PhSerialPn532Transport::PhSerialPn532Transport(PhSerialServer &server,
                                               std::string path)
    : _impl(std::make_unique<Impl>(server, std::move(path))) {}

PhSerialPn532Transport::~PhSerialPn532Transport() {
  if (_impl->subscription)
    _impl->server.unsubscribe(_impl->subscription);
}

bool PhSerialPn532Transport::open() {
  PhSerialConfig config;
  config.baud =
      115200; // the board's default; it can be changed but nobody does
  _impl->subscription = _impl->server.subscribe(
      _impl->path, config, [this](const std::string &chunk) {
        std::lock_guard<std::mutex> lock(_impl->mutex);
        _impl->pending += chunk;
      });
  return _impl->subscription != 0;
}

bool PhSerialPn532Transport::send(const std::string &frame) {
  return _impl->subscription != 0 && _impl->server.send(_impl->path, frame);
}

bool PhSerialPn532Transport::drain(std::string &into) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  into += _impl->pending;
  _impl->pending.clear();
  return _impl->subscription != 0;
}

// ── Command layer ────────────────────────────────────────────────────────

PhPn532::PhPn532(PhPn532Transport &transport) : _transport(transport) {}

bool PhPn532::command(uint8_t code, const std::string &data,
                      std::chrono::milliseconds timeout,
                      std::string &response) {
  std::string payload;
  payload += kHostToChip;
  payload += static_cast<char>(code);
  payload += data;
  if (!_transport.send(phPn532BuildFrame(payload)))
    return false;

  // The ACK says the chip heard; the data frame says it finished. Both have to
  // be waited for, and the second can be far behind the first -- a poll for a
  // card takes as long as the card takes to arrive.
  bool acknowledged = false;
  const auto ackDeadline = std::chrono::steady_clock::now() + kAckTimeout;
  const auto deadline =
      std::chrono::steady_clock::now() + timeout + kAckTimeout;
  for (;;) {
    _transport.drain(_buffer);
    std::string frame;
    const PhPn532FrameKind kind = phPn532TakeFrame(_buffer, frame);
    if (kind == PhPn532FrameKind::Ack) {
      acknowledged = true;
      continue;
    }
    if (kind == PhPn532FrameKind::Nack)
      return false;
    if (kind == PhPn532FrameKind::Data) {
      // D5 <code+1> is this command's answer; anything else is not ours.
      if (frame.size() < 2 || frame[0] != kChipToHost ||
          at(frame, 1) != code + 1)
        return false;
      response = frame.substr(2);
      return true;
    }

    const auto now = std::chrono::steady_clock::now();
    if (!acknowledged && now >= ackDeadline)
      return false; // nothing is listening on this port
    if (now >= deadline)
      return false;
    std::this_thread::sleep_for(kPollInterval);
  }
}

std::string PhPn532::firmwareVersion() {
  std::string response;
  if (!command(kCmdGetFirmwareVersion, {}, std::chrono::milliseconds(200),
               response) ||
      response.size() < 4)
    return {};
  // IC, version, revision, support.
  return std::to_string(at(response, 1)) + "." +
         std::to_string(at(response, 2));
}

bool PhPn532::configureSam() {
  std::string response;
  // Normal mode, a 1 second timeout, and no IRQ pin -- this driver polls.
  return command(kCmdSamConfiguration, bytes({0x01, 0x14, 0x00}),
                 std::chrono::milliseconds(200), response);
}

bool PhPn532::listPassiveTarget(std::chrono::milliseconds timeout,
                                std::string &uid, uint8_t &sak) {
  std::string response;
  // One target, 106 kbps Type A.
  if (!command(kCmdInListPassiveTarget, bytes({0x01, 0x00}), timeout, response))
    return false;
  // NbTg, Tg, SENS_RES(2), SEL_RES, NFCID length, NFCID...
  if (response.size() < 6 || at(response, 0) == 0)
    return false;
  _target = at(response, 1);
  sak = at(response, 4);
  const size_t idLength = at(response, 5);
  if (response.size() < 6 + idLength || idLength == 0)
    return false;
  uid = response.substr(6, idLength);
  return true;
}

bool PhPn532::release() {
  std::string response;
  return command(kCmdInRelease, std::string(1, static_cast<char>(_target)),
                 std::chrono::milliseconds(200), response);
}

bool PhPn532::exchange(const std::string &data,
                       std::chrono::milliseconds timeout, std::string &out) {
  std::string response;
  if (!command(kCmdInDataExchange,
               std::string(1, static_cast<char>(_target)) + data, timeout,
               response) ||
      response.empty())
    return false;
  // The status byte is the chip's, not the card's: a non-zero value means the
  // exchange never happened, so there is nothing after it to read.
  if (at(response, 0) != 0x00)
    return false;
  out = response.substr(1);
  return true;
}

// ── Reader ───────────────────────────────────────────────────────────────

namespace {
constexpr auto kListTimeout = std::chrono::milliseconds(150);
} // namespace

struct PhPn532Reader::Impl {
  std::unique_ptr<PhPn532Transport> transport;
  std::unique_ptr<PhPn532> chip;

  bool cardPresent = false;
  int misses = 0;
  PhRfidTag tag;
  std::string uid;
};

PhPn532Reader::PhPn532Reader(std::unique_ptr<PhPn532Transport> transport)
    : _impl(std::make_unique<Impl>()) {
  _impl->transport = std::move(transport);
}

PhPn532Reader::~PhPn532Reader() = default;

bool PhPn532Reader::open() {
  if (!_impl->transport)
    return false;
  _impl->chip = std::make_unique<PhPn532>(*_impl->transport);
  const std::string version = _impl->chip->firmwareVersion();
  if (version.empty()) {
    _impl->chip.reset();
    return false;
  }
  if (!_impl->chip->configureSam()) {
    PH_LOG_WARN("pn532: the chip answered but refused SAM configuration");
    _impl->chip.reset();
    return false;
  }
  PH_LOG_INFO("pn532: firmware {}", version);
  return true;
}

bool PhPn532Reader::activate(PhRfidTag &tag) {
  std::string uid;
  uint8_t sak = 0;
  if (!_impl->chip->listPassiveTarget(kListTimeout, uid, sak))
    return false;

  tag = PhRfidTag{};
  tag.uid = phRfidToHex(uid);
  tag.technology = PhRfidTechnology::Iso14443A;
  phDescribeIso14443aCard(sak, tag);
  _impl->uid = uid;
  return true;
}

bool PhPn532Reader::waitInsertion(std::chrono::milliseconds timeout,
                                  PhRfidTag &tag) {
  if (!_impl->chip || _impl->cardPresent)
    return false;

  const auto deadline = std::chrono::steady_clock::now() + timeout;
  do {
    PhRfidTag found;
    if (activate(found)) {
      // ⚠️ Released straight away, for the same reason the other drivers halt
      // a card after looking at it: a target the chip still holds selected is
      // not found by the next poll, and the graph would see it arrive and
      // leave over and over.
      _impl->chip->release();
      _impl->tag = found;
      _impl->cardPresent = true;
      _impl->misses = 0;
      tag = found;
      return true;
    }
    if (std::chrono::steady_clock::now() >= deadline)
      break;
  } while (std::chrono::steady_clock::now() < deadline);
  return false;
}

bool PhPn532Reader::waitRemoval(std::chrono::milliseconds timeout) {
  if (!_impl->chip || !_impl->cardPresent)
    return false;

  const auto deadline = std::chrono::steady_clock::now() + timeout;
  do {
    PhRfidTag stillThere;
    if (activate(stillThere)) {
      _impl->chip->release();
      _impl->misses = 0;
    } else if (++_impl->misses >= kRfidMissesBeforeRemoval) {
      _impl->misses = 0;
      _impl->cardPresent = false;
      return true;
    }
    if (std::chrono::steady_clock::now() >= deadline)
      break;
  } while (std::chrono::steady_clock::now() < deadline);
  return false;
}

bool PhPn532Reader::readBlocks(int block, int count, const PhRfidKeyBytes &key,
                               std::string &out) {
  if (!_impl->chip || !_impl->cardPresent || block < 0 || count <= 0)
    return false;
  const PhRfidBlockLayout &layout = _impl->tag.layout;
  if (layout.blockSize <= 0 || block + count > layout.blockCount)
    return false;

  // The polls release the target, so a read selects it again.
  PhRfidTag ignored;
  if (!activate(ignored))
    return false;

  std::string collected;
  const bool classic = layout.blocksPerSector > 0;
  const std::string classicKey = phRfidClassicKey(key);
  for (int at = block; at < block + count;) {
    if (classic) {
      const uint8_t authCommand =
          key.kind == PhRfidKeyKind::MifareB ? 0x61 : 0x60;
      std::string authenticate = bytes({authCommand, at}) + classicKey +
                                 _impl->uid.substr(_impl->uid.size() - 4, 4);
      std::string ignoredAnswer;
      if (!_impl->chip->exchange(authenticate, std::chrono::milliseconds(200),
                                 ignoredAnswer)) {
        _impl->chip->release();
        return false;
      }
    }
    std::string data;
    if (!_impl->chip->exchange(bytes({0x30, at}),
                               std::chrono::milliseconds(200), data) ||
        data.size() < 16) {
      _impl->chip->release();
      return false;
    }
    collected += data.substr(0, 16);
    at += classic ? 1 : 4; // a Type 2 READ answers with four pages
  }
  _impl->chip->release();

  out = collected.substr(0, static_cast<size_t>(count) * layout.blockSize);
  return true;
}

bool PhPn532Reader::writeBlocks(int block, const std::string &data,
                                const PhRfidKeyBytes &key) {
  if (!_impl->chip || !_impl->cardPresent || block < 0 || data.empty())
    return false;
  const PhRfidBlockLayout &layout = _impl->tag.layout;
  if (layout.blockSize <= 0 ||
      data.size() % static_cast<size_t>(layout.blockSize) != 0)
    return false;
  const int count = static_cast<int>(data.size()) / layout.blockSize;
  if (block + count > layout.blockCount)
    return false;

  PhRfidTag ignored;
  if (!activate(ignored))
    return false;

  const bool classic = layout.blocksPerSector > 0;
  const std::string classicKey = phRfidClassicKey(key);
  bool ok = true;
  for (int i = 0; i < count && ok; ++i) {
    const int page = block + i;
    const std::string chunk =
        data.substr(static_cast<size_t>(i) * layout.blockSize,
                    static_cast<size_t>(layout.blockSize));
    std::string answer;
    if (classic) {
      const uint8_t authCommand =
          key.kind == PhRfidKeyKind::MifareB ? 0x61 : 0x60;
      ok =
          _impl->chip->exchange(bytes({authCommand, page}) + classicKey +
                                    _impl->uid.substr(_impl->uid.size() - 4, 4),
                                std::chrono::milliseconds(200), answer) &&
          _impl->chip->exchange(bytes({0xA0, page}) + chunk,
                                std::chrono::milliseconds(200), answer);
    } else {
      // Type 2 carries its four bytes in the write itself.
      ok = _impl->chip->exchange(bytes({0xA2, page}) + chunk,
                                 std::chrono::milliseconds(200), answer);
    }
  }
  _impl->chip->release();
  return ok;
}
