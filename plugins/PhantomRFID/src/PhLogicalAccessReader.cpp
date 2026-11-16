#include "PhLogicalAccessReader.hpp"

#include <core/PhLog.hpp>

#include <logicalaccess/cards/chip.hpp>
#include <logicalaccess/cards/readercardadapter.hpp>
#include <logicalaccess/lla_fwd.hpp>
#include <logicalaccess/plugins/cards/mifare/mifareaccessinfo.hpp>
#include <logicalaccess/plugins/cards/mifare/mifarechip.hpp>
#include <logicalaccess/plugins/cards/mifare/mifarecommands.hpp>
#include <logicalaccess/plugins/cards/mifare/mifarekey.hpp>
#include <logicalaccess/plugins/cards/mifareultralight/mifareultralightchip.hpp>
#include <logicalaccess/plugins/cards/mifareultralight/mifareultralightcommands.hpp>
#include <logicalaccess/readerproviders/readerunit.hpp>

namespace lla = logicalaccess;

namespace {

std::string toStdString(const ByteVector &bytes) {
  return std::string(reinterpret_cast<const char *>(bytes.data()),
                     bytes.size());
}

ByteVector toByteVector(const std::string &bytes) {
  return ByteVector(bytes.begin(), bytes.end());
}

// How the card's memory is addressed, read off the chip rather than parsed out
// of its type name -- LLA already models this, and a name table would be a
// second answer to the same question.
PhRfidBlockLayout layoutOf(const std::shared_ptr<lla::Chip> &chip) {
  PhRfidBlockLayout layout;
  if (auto mifare = std::dynamic_pointer_cast<lla::MifareChip>(chip)) {
    const int sectors = static_cast<int>(mifare->getNbSectors());
    layout.blockSize = 16;
    layout.blocksPerSector = 4;
    // A 4K card's sectors past the 32nd hold 16 blocks, not 4. Multiplying
    // throughout would report a 4K card as smaller than it is, and a read of
    // the upper half would be refused before it ever reached the card.
    layout.blockCount =
        sectors <= 32 ? sectors * 4 : 32 * 4 + (sectors - 32) * 16;
  } else if (auto ultralight =
                 std::dynamic_pointer_cast<lla::MifareUltralightChip>(chip)) {
    layout.blockSize = 4;
    layout.blocksPerSector = 0;
    layout.blockCount = static_cast<int>(ultralight->getNbBlocks());
  }
  return layout;
}

// LLA's key kinds. NtagPassword and DesFireAes do not reach the Mifare command
// set, so they resolve to key A rather than silently meaning something else.
lla::MifareKeyType mifareKeyType(PhRfidKeyKind kind) {
  return kind == PhRfidKeyKind::MifareB ? lla::MifareKeyType::KT_KEY_B
                                        : lla::MifareKeyType::KT_KEY_A;
}

} // namespace

struct PhLogicalAccessReader::Impl {
  // ⚠️ The unit only holds a weak_ptr to its provider, and the backends build a
  // new provider on every LibraryManager::getReaderProvider() call -- so nobody
  // else keeps it alive. Once it goes, the PC/SC context goes with it and the
  // unit's next poll dereferences the expired provider. Declared before the
  // unit so it is released after it.
  std::shared_ptr<lla::ReaderProvider> provider;
  std::shared_ptr<lla::ReaderUnit> unit;
  bool readerOpen = false;
  PhRfidTag tag; // the card last seen, kept across the poll that disconnects
  bool cardPresent = false;
  // The last failure to identify a card, said once: a card LLA cannot read
  // fails the same way on every poll for as long as it lies there.
  std::string lastInsertionError;

  void insertionFailed(const std::string &error) {
    if (error != lastInsertionError)
      PH_LOG_WARN("logicalaccess: cannot read the card in the field: {} "
                  "(said once while it lasts)",
                  error);
    lastInsertionError = error;
    try {
      unit->disconnect();
    } catch (...) {
    }
  }
};

PhLogicalAccessReader::PhLogicalAccessReader(
    std::shared_ptr<lla::ReaderProvider> provider,
    std::shared_ptr<lla::ReaderUnit> unit)
    : _impl(std::make_unique<Impl>()) {
  _impl->provider = std::move(provider);
  _impl->unit = std::move(unit);
}

PhLogicalAccessReader::~PhLogicalAccessReader() {
  try {
    if (_impl->cardPresent)
      _impl->unit->disconnect();
    if (_impl->readerOpen)
      _impl->unit->disconnectFromReader();
  } catch (const std::exception &error) {
    PH_LOG_WARN("logicalaccess: closing the reader threw: {}", error.what());
  } catch (...) {
  }
}

bool PhLogicalAccessReader::open() {
  try {
    _impl->readerOpen = _impl->unit->connectToReader();
  } catch (const std::exception &error) {
    PH_LOG_WARN("logicalaccess: cannot open reader: {}", error.what());
    _impl->readerOpen = false;
  } catch (...) {
    _impl->readerOpen = false;
  }
  return _impl->readerOpen;
}

bool PhLogicalAccessReader::waitInsertion(std::chrono::milliseconds timeout,
                                          PhRfidTag &tag) {
  if (!_impl->readerOpen)
    return false;
  try {
    if (!_impl->unit->waitInsertion(static_cast<unsigned int>(timeout.count())))
      return false;
    if (!_impl->unit->connect())
      return false;

    std::shared_ptr<lla::Chip> chip = _impl->unit->getSingleChip();
    if (!chip) {
      _impl->unit->disconnect();
      return false;
    }

    _impl->tag = PhRfidTag{};
    _impl->tag.uid = phRfidToHex(toStdString(chip->getChipIdentifier()));
    _impl->tag.cardType = chip->getCardType();
    _impl->tag.technology = PhRfidTechnology::Iso14443A;
    _impl->tag.layout = layoutOf(chip);
    _impl->cardPresent = true;
    _impl->lastInsertionError.clear();
    tag = _impl->tag;
    return true;
  } catch (const std::exception &error) {
    _impl->insertionFailed(error.what());
    return false;
  } catch (...) {
    _impl->insertionFailed("unknown error");
    return false;
  }
}

bool PhLogicalAccessReader::waitRemoval(std::chrono::milliseconds timeout) {
  if (!_impl->readerOpen)
    return false;
  try {
    // This ends the card session on its own (see ensureCardSession).
    if (!_impl->unit->waitRemoval(static_cast<unsigned int>(timeout.count())))
      return false;
    _impl->cardPresent = false;
    return true;
  } catch (const std::exception &error) {
    PH_LOG_WARN("logicalaccess: waiting for removal threw: {}", error.what());
    return false;
  } catch (...) {
    return false;
  }
}

bool PhLogicalAccessReader::ensureCardSession() {
  if (!_impl->readerOpen || !_impl->cardPresent)
    return false;
  try {
    if (_impl->unit->isConnected())
      return true;
    return _impl->unit->connect();
  } catch (const std::exception &error) {
    PH_LOG_WARN("logicalaccess: reconnecting to the card threw: {}",
                error.what());
    return false;
  } catch (...) {
    return false;
  }
}

bool PhLogicalAccessReader::readBlocks(int block, int count,
                                       const PhRfidKeyBytes &key,
                                       std::string &out) {
  if (!ensureCardSession() || block < 0 || count <= 0)
    return false;
  try {
    std::shared_ptr<lla::Chip> chip = _impl->unit->getSingleChip();
    if (!chip)
      return false;

    if (auto mifare = std::dynamic_pointer_cast<lla::MifareCommands>(
            chip->getCommands())) {
      const PhRfidBlockLayout layout = layoutOf(chip);
      std::string bytes;
      for (int at = block; at < block + count; ++at) {
        // Authentication is per sector, and a read that crosses one has to
        // re-authenticate. Doing it per block costs a command and removes the
        // arithmetic that would otherwise decide when to.
        const int sector =
            layout.blocksPerSector > 0 ? at / layout.blocksPerSector : 0;
        auto mifareKey =
            key.bytes.empty()
                ? std::make_shared<lla::MifareKey>()
                : std::make_shared<lla::MifareKey>(toByteVector(key.bytes));
        mifare->authenticate(
            mifareKeyType(key.kind), mifareKey, sector,
            at % (layout.blocksPerSector > 0 ? layout.blocksPerSector : 1),
            false);
        bytes += toStdString(
            mifare->readBinary(static_cast<unsigned char>(at),
                               static_cast<size_t>(layout.blockSize)));
      }
      out = std::move(bytes);
      return true;
    }

    if (auto ultralight =
            std::dynamic_pointer_cast<lla::MifareUltralightCommands>(
                chip->getCommands())) {
      // Pages, and no key: an Ultralight's read is unauthenticated.
      out = toStdString(ultralight->readPages(block, block + count - 1));
      return true;
    }
  } catch (const std::exception &error) {
    PH_LOG_WARN("logicalaccess: read failed: {}", error.what());
  } catch (...) {
  }
  return false;
}

bool PhLogicalAccessReader::writeBlocks(int block, const std::string &data,
                                        const PhRfidKeyBytes &key) {
  if (!ensureCardSession() || block < 0 || data.empty())
    return false;
  try {
    std::shared_ptr<lla::Chip> chip = _impl->unit->getSingleChip();
    if (!chip)
      return false;
    const PhRfidBlockLayout layout = layoutOf(chip);
    if (layout.blockSize <= 0 ||
        data.size() % static_cast<size_t>(layout.blockSize) != 0)
      return false;
    const int count = static_cast<int>(data.size()) / layout.blockSize;

    if (auto mifare = std::dynamic_pointer_cast<lla::MifareCommands>(
            chip->getCommands())) {
      for (int i = 0; i < count; ++i) {
        const int at = block + i;
        const int sector =
            layout.blocksPerSector > 0 ? at / layout.blocksPerSector : 0;
        auto mifareKey =
            key.bytes.empty()
                ? std::make_shared<lla::MifareKey>()
                : std::make_shared<lla::MifareKey>(toByteVector(key.bytes));
        mifare->authenticate(
            mifareKeyType(key.kind), mifareKey, sector,
            at % (layout.blocksPerSector > 0 ? layout.blocksPerSector : 1),
            true);
        mifare->updateBinary(
            static_cast<unsigned char>(at),
            toByteVector(data.substr(static_cast<size_t>(i) * layout.blockSize,
                                     static_cast<size_t>(layout.blockSize))));
      }
      return true;
    }

    if (auto ultralight =
            std::dynamic_pointer_cast<lla::MifareUltralightCommands>(
                chip->getCommands())) {
      ultralight->writePages(block, block + count - 1, toByteVector(data));
      return true;
    }
  } catch (const std::exception &error) {
    PH_LOG_WARN("logicalaccess: write failed: {}", error.what());
  } catch (...) {
  }
  return false;
}

bool PhLogicalAccessReader::transmitApdu(const std::string &tx,
                                         std::string &rx) {
  if (!ensureCardSession() || tx.empty())
    return false;
  try {
    auto adapter = _impl->unit->getDefaultReaderCardAdapter();
    if (!adapter)
      return false;
    rx = toStdString(adapter->sendCommand(toByteVector(tx)));
    return true;
  } catch (const std::exception &error) {
    PH_LOG_WARN("logicalaccess: APDU failed: {}", error.what());
  } catch (...) {
  }
  return false;
}
