#include "PhMfrc522Reader.hpp"

#include <core/PhLog.hpp>
#include "PhIso14443a.hpp"

#include <thread>

namespace {
constexpr auto kPollInterval = std::chrono::milliseconds(50);
} // namespace

struct PhMfrc522Reader::Impl {
  std::unique_ptr<PhMfrc522Bus> bus;
  std::unique_ptr<PhMfrc522> chip;

  bool cardPresent = false;
  int misses = 0;
  PhRfidTag tag;
  std::string uid; // raw bytes, for Crypto1 authentication
};

PhMfrc522Reader::PhMfrc522Reader(std::unique_ptr<PhMfrc522Bus> bus)
    : _impl(std::make_unique<Impl>()) {
  _impl->bus = std::move(bus);
}

PhMfrc522Reader::~PhMfrc522Reader() {
  if (_impl->chip)
    _impl->chip->antenna(false);
}

bool PhMfrc522Reader::open() {
  if (!_impl->bus)
    return false;
  _impl->chip = std::make_unique<PhMfrc522>(*_impl->bus);
  if (!_impl->chip->initialize()) {
    _impl->chip.reset();
    return false;
  }
  return true;
}

bool PhMfrc522Reader::activate(PhRfidTag &tag, bool leaveActive) {
  std::string atqa;
  if (!_impl->chip->wakeUp(atqa))
    return false;

  std::string uid;
  uint8_t sak = 0;
  if (!_impl->chip->select(uid, sak))
    return false;

  tag = PhRfidTag{};
  tag.uid = phRfidToHex(uid);
  tag.technology = PhRfidTechnology::Iso14443A;
  phDescribeIso14443aCard(sak, tag);
  _impl->uid = uid;

  if (!leaveActive)
    _impl->chip->halt();
  return true;
}

bool PhMfrc522Reader::waitInsertion(std::chrono::milliseconds timeout,
                                    PhRfidTag &tag) {
  if (!_impl->chip || _impl->cardPresent)
    return false;

  const auto deadline = std::chrono::steady_clock::now() + timeout;
  do {
    PhRfidTag found;
    if (activate(found, false)) {
      _impl->tag = found;
      _impl->cardPresent = true;
      _impl->misses = 0;
      tag = found;
      return true;
    }
    if (std::chrono::steady_clock::now() >= deadline)
      break;
    std::this_thread::sleep_for(kPollInterval);
  } while (std::chrono::steady_clock::now() < deadline);
  return false;
}

bool PhMfrc522Reader::waitRemoval(std::chrono::milliseconds timeout) {
  if (!_impl->chip || !_impl->cardPresent)
    return false;

  const auto deadline = std::chrono::steady_clock::now() + timeout;
  do {
    PhRfidTag stillThere;
    if (activate(stillThere, false)) {
      _impl->misses = 0;
    } else if (++_impl->misses >= kRfidMissesBeforeRemoval) {
      _impl->misses = 0;
      _impl->cardPresent = false;
      return true;
    }
    if (std::chrono::steady_clock::now() >= deadline)
      break;
    std::this_thread::sleep_for(kPollInterval);
  } while (std::chrono::steady_clock::now() < deadline);
  return false;
}

bool PhMfrc522Reader::readBlocks(int block, int count,
                                 const PhRfidKeyBytes &key, std::string &out) {
  if (!_impl->chip || !_impl->cardPresent || block < 0 || count <= 0)
    return false;
  const PhRfidBlockLayout &layout = _impl->tag.layout;
  if (layout.blockSize <= 0 || block + count > layout.blockCount)
    return false;

  // The polls park the card in HALT, so a read starts by waking it again.
  PhRfidTag ignored;
  if (!activate(ignored, true))
    return false;

  std::string collected;
  const bool classic = layout.blocksPerSector > 0;
  for (int at = block; at < block + count;) {
    if (classic) {
      // Crypto1 is per sector, and the key has to be presented again for each
      // one. Authenticating per block costs a command and removes the
      // bookkeeping that would otherwise decide when to.
      if (!_impl->chip->authenticate(key.kind, phRfidClassicKey(key), at,
                                     _impl->uid)) {
        _impl->chip->stopCrypto();
        return false;
      }
      std::string data;
      if (!_impl->chip->readBlock(at, data)) {
        _impl->chip->stopCrypto();
        return false;
      }
      collected += data;
      ++at;
    } else {
      // READ hands back four pages whatever is asked for.
      std::string data;
      if (!_impl->chip->readPages(at, data) || data.size() < 16)
        return false;
      collected += data;
      at += 4;
    }
  }
  if (classic)
    _impl->chip->stopCrypto();

  out = collected.substr(0, static_cast<size_t>(count) * layout.blockSize);
  return true;
}

bool PhMfrc522Reader::writeBlocks(int block, const std::string &data,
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
  if (!activate(ignored, true))
    return false;

  const bool classic = layout.blocksPerSector > 0;
  for (int i = 0; i < count; ++i) {
    const int at = block + i;
    const std::string chunk =
        data.substr(static_cast<size_t>(i) * layout.blockSize,
                    static_cast<size_t>(layout.blockSize));
    if (classic) {
      if (!_impl->chip->authenticate(key.kind, phRfidClassicKey(key), at,
                                     _impl->uid) ||
          !_impl->chip->writeBlock(at, chunk)) {
        _impl->chip->stopCrypto();
        return false;
      }
    } else if (!_impl->chip->writePage(at, chunk)) {
      return false;
    }
  }
  if (classic)
    _impl->chip->stopCrypto();
  return true;
}
