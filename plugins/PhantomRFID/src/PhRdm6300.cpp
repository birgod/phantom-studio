#include "PhRdm6300.hpp"

#include <core/PhLog.hpp>
#include <serial/PhSerial.hpp>
#include <serial/PhSerialServer.hpp>

#include <cctype>
#include <mutex>
#include <thread>

namespace {

constexpr char kStx = '\x02';
constexpr char kEtx = '\x03';
// STX, ten hex digits of identity, two of checksum, ETX.
constexpr size_t kFrameLength = 14;

// How long a silence means the tag has gone.
//
// The module repeats while a tag is present, at a few frames a second, so this
// only has to outlast the gap between repeats. ⚠️ Some clones send once per
// presentation instead of repeating; on those a tag will appear and then be
// reported as removed a second later, while still sitting on the coil. There
// is nothing in the protocol to tell the two apart.
constexpr auto kSilenceMeansGone = std::chrono::milliseconds(1000);

constexpr auto kPollInterval = std::chrono::milliseconds(20);

int hexDigit(char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  return -1;
}

} // namespace

bool phRdm6300TakeFrame(std::string &buffer, PhRdm6300Frame &frame) {
  for (;;) {
    const size_t start = buffer.find(kStx);
    if (start == std::string::npos) {
      // Nothing here is the beginning of a frame; none of it is worth keeping.
      buffer.clear();
      return false;
    }
    if (start > 0)
      buffer.erase(0, start); // drop the noise before it
    if (buffer.size() < kFrameLength)
      return false; // the rest has not arrived yet

    const std::string candidate = buffer.substr(0, kFrameLength);
    if (candidate[kFrameLength - 1] != kEtx) {
      // Not a frame after all -- that STX was noise. Skip it and look again
      // rather than waiting forever for an ETX that is not coming.
      buffer.erase(0, 1);
      continue;
    }

    unsigned char decoded[6] = {};
    bool valid = true;
    for (int i = 0; i < 6 && valid; ++i) {
      const int high = hexDigit(candidate[1 + i * 2]);
      const int low = hexDigit(candidate[2 + i * 2]);
      if (high < 0 || low < 0)
        valid = false;
      else
        decoded[i] = static_cast<unsigned char>((high << 4) | low);
    }

    unsigned char checksum = 0;
    for (int i = 0; i < 5; ++i)
      checksum ^= decoded[i];
    if (!valid || checksum != decoded[5]) {
      buffer.erase(0, 1);
      continue;
    }

    frame.uid = std::string(candidate, 1, 10);
    for (char &c : frame.uid)
      c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    buffer.erase(0, kFrameLength);
    return true;
  }
}

// ── Serial source ────────────────────────────────────────────────────────

struct PhSerialRdm6300Source::Impl {
  PhSerialServer &server;
  std::string path;
  uint64_t subscription = 0;

  std::mutex mutex;
  std::string pending;

  Impl(PhSerialServer &s, std::string p) : server(s), path(std::move(p)) {}
};

PhSerialRdm6300Source::PhSerialRdm6300Source(PhSerialServer &server,
                                             std::string path)
    : _impl(std::make_unique<Impl>(server, std::move(path))) {}

PhSerialRdm6300Source::~PhSerialRdm6300Source() {
  if (_impl->subscription)
    _impl->server.unsubscribe(_impl->subscription);
}

bool PhSerialRdm6300Source::open() {
  PhSerialConfig config;
  config.baud = 9600; // fixed in the module; there is nothing to choose
  _impl->subscription = _impl->server.subscribe(
      _impl->path, config, [this](const std::string &chunk) {
        std::lock_guard<std::mutex> lock(_impl->mutex);
        _impl->pending += chunk;
      });
  if (_impl->subscription == 0)
    PH_LOG_WARN("rdm6300: cannot open {}", _impl->path);
  return _impl->subscription != 0;
}

bool PhSerialRdm6300Source::drain(std::string &into) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  into += _impl->pending;
  _impl->pending.clear();
  return _impl->subscription != 0;
}

// ── Reader ───────────────────────────────────────────────────────────────

struct PhRdm6300Reader::Impl {
  std::unique_ptr<PhRdm6300Source> source;
  std::string buffer;
  bool cardPresent = false;
  std::string uid;
  std::chrono::steady_clock::time_point lastFrame;
};

PhRdm6300Reader::PhRdm6300Reader(std::unique_ptr<PhRdm6300Source> source)
    : _impl(std::make_unique<Impl>()) {
  _impl->source = std::move(source);
}

PhRdm6300Reader::~PhRdm6300Reader() = default;

bool PhRdm6300Reader::waitInsertion(std::chrono::milliseconds timeout,
                                    PhRfidTag &tag) {
  if (!_impl->source || _impl->cardPresent)
    return false;

  const auto deadline = std::chrono::steady_clock::now() + timeout;
  do {
    _impl->source->drain(_impl->buffer);
    PhRdm6300Frame frame;
    if (phRdm6300TakeFrame(_impl->buffer, frame)) {
      _impl->cardPresent = true;
      _impl->uid = frame.uid;
      _impl->lastFrame = std::chrono::steady_clock::now();
      tag = PhRfidTag{};
      tag.uid = frame.uid;
      tag.technology = PhRfidTechnology::LowFrequency;
      tag.cardType = "EM4100";
      // No memory: a 125 kHz tag of this kind is an identity and nothing else.
      return true;
    }
    if (std::chrono::steady_clock::now() >= deadline)
      break;
    std::this_thread::sleep_for(kPollInterval);
  } while (std::chrono::steady_clock::now() < deadline);
  return false;
}

bool PhRdm6300Reader::waitRemoval(std::chrono::milliseconds timeout) {
  if (!_impl->source || !_impl->cardPresent)
    return false;

  const auto deadline = std::chrono::steady_clock::now() + timeout;
  do {
    _impl->source->drain(_impl->buffer);
    PhRdm6300Frame frame;
    // Every repeat of the same identity is the tag saying it is still there.
    while (phRdm6300TakeFrame(_impl->buffer, frame)) {
      if (frame.uid == _impl->uid)
        _impl->lastFrame = std::chrono::steady_clock::now();
    }
    if (std::chrono::steady_clock::now() - _impl->lastFrame >
        kSilenceMeansGone) {
      _impl->cardPresent = false;
      return true;
    }
    if (std::chrono::steady_clock::now() >= deadline)
      break;
    std::this_thread::sleep_for(kPollInterval);
  } while (std::chrono::steady_clock::now() < deadline);
  return false;
}
