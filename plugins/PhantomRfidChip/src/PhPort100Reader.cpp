#include "PhPort100Reader.hpp"
#include <PhLog.hpp>
#include <thread>

namespace {

// How often the field is asked while waiting. Short enough that a card feels
// immediate, long enough not to spin.
constexpr auto kPollInterval = std::chrono::milliseconds(50);
constexpr auto kExchangeTimeout = std::chrono::milliseconds(30);

// Consecutive empty polls before a card counts as gone. The reader loop calls
// waitRemoval in 100 ms slices, so this is roughly a third of a second of
// silence -- long enough to ride out one flaky exchange, short enough that
// taking a card away still feels immediate.
constexpr int kMissesBeforeRemoval = 3;

std::string bytes(std::initializer_list<int> values) {
  std::string out;
  for (int value : values)
    out += static_cast<char>(value);
  return out;
}

// (key, value) pairs for PhPort100Chipset::setProtocol.
std::string protocol(std::initializer_list<int> keyValues) {
  return bytes(keyValues);
}

// What the card is, from the SAK byte the selection returned. The table is
// short because it only has to name what this driver can then do.
void describeFromSak(unsigned char sak, PhRfidTag &tag) {
  switch (sak) {
  case 0x00:
    tag.cardType = "NTAG/Ultralight";
    // Pages of 4 bytes, no sectors. The count is refined by GET_VERSION.
    tag.layout = {.blockCount = 16, .blockSize = 4, .blocksPerSector = 0};
    break;
  case 0x08:
    tag.cardType = "Mifare1K";
    tag.layout = {.blockCount = 64, .blockSize = 16, .blocksPerSector = 4};
    break;
  case 0x18:
    tag.cardType = "Mifare4K";
    tag.layout = {.blockCount = 256, .blockSize = 16, .blocksPerSector = 4};
    break;
  case 0x20:
    tag.cardType = "ISO14443-4";
    break;
  case 0x28:
    tag.cardType = "Mifare1K+ISO14443-4";
    tag.layout = {.blockCount = 64, .blockSize = 16, .blocksPerSector = 4};
    break;
  default:
    tag.cardType = "ISO14443A";
    break;
  }
}

// Total pages, from the storage-size byte GET_VERSION reports. Only the parts
// that exist are listed; anything else keeps the Ultralight assumption, which
// is the smallest and therefore the safe one.
int pagesFromVersion(unsigned char storageSize) {
  switch (storageSize) {
  case 0x0B:
    return 20; // NTAG210 / MF0UL11
  case 0x0E:
    return 41; // NTAG212 / MF0UL21
  case 0x0F:
    return 45; // NTAG213
  case 0x11:
    return 135; // NTAG215
  case 0x13:
    return 231; // NTAG216
  default:
    return 0;
  }
}

} // namespace

struct PhPort100Reader::Impl {
  PhPort100Device device;
  PhPort100Transport transport;
  std::unique_ptr<PhPort100Chipset> chipset;

  bool cardPresent = false;
  // Whether a card is currently SELECTed, so HLTA is only sent when there is
  // something to halt.
  bool selected = false;
  // Consecutive polls that found nothing. One miss is not a departure: RF is
  // noisy, and a card that flickers out for a frame would otherwise be
  // reported as removed and immediately rediscovered, over and over.
  int misses = 0;
  PhRfidTag tag;
};

PhPort100Reader::PhPort100Reader(const PhPort100Device &device)
    : _impl(std::make_unique<Impl>()) {
  _impl->device = device;
}

PhPort100Reader::~PhPort100Reader() {
  if (_impl->chipset)
    _impl->chipset->switchRf(false);
  _impl->transport.close();
}

bool PhPort100Reader::open() {
  if (!_impl->transport.open(_impl->device))
    return false;
  _impl->chipset = std::make_unique<PhPort100Chipset>(_impl->transport);
  if (!_impl->chipset->initialize()) {
    PH_LOG_WARN("port100: {} did not answer initialization",
                _impl->device.id());
    _impl->chipset.reset();
    _impl->transport.close();
    return false;
  }
  PH_LOG_INFO("port100: {} firmware {}", _impl->device.product,
              _impl->chipset->firmwareVersion());
  return true;
}

bool PhPort100Reader::activateTypeA(PhRfidTag &tag, bool leaveActive) {
  PhPort100Chipset &chip = *_impl->chipset;
  if (!chip.setRf("106A") || !chip.setProtocolDefaults())
    return false;
  // SENS_REQ is a 7-bit command with no CRC and odd parity -- the only frame in
  // the exchange that is not whole bytes.
  if (!chip.setProtocol(protocol(
          {PhPort100Chipset::kInitialGuardTime, 6, PhPort100Chipset::kAddCrc, 0,
           PhPort100Chipset::kCheckCrc, 0, PhPort100Chipset::kCheckParity, 1,
           PhPort100Chipset::kLastByteBitCount, 7})))
    return false;

  std::string sensRes;
  if (!chip.communicate(bytes({0x52}), kExchangeTimeout, sensRes) ||
      sensRes.size() != 2)
    return false;

  if (!chip.setProtocol(protocol({PhPort100Chipset::kAddParity, 1,
                                  PhPort100Chipset::kLastByteBitCount, 8})))
    return false;

  // Cascade levels 1..3. A UID longer than four bytes arrives a level at a
  // time, and the low bit of the SAK says whether another level follows.
  std::string uid;
  unsigned char sak = 0;
  for (int selectCommand : {0x93, 0x95, 0x97}) {
    if (!chip.setProtocol(protocol(
            {PhPort100Chipset::kAddCrc, 0, PhPort100Chipset::kCheckCrc, 0})))
      return false;
    std::string sddRes;
    if (!chip.communicate(bytes({selectCommand, 0x20}), kExchangeTimeout,
                          sddRes) ||
        sddRes.size() != 5)
      return false;

    if (!chip.setProtocol(protocol(
            {PhPort100Chipset::kAddCrc, 1, PhPort100Chipset::kCheckCrc, 1})))
      return false;
    std::string selRes;
    if (!chip.communicate(bytes({selectCommand, 0x70}) + sddRes,
                          kExchangeTimeout, selRes) ||
        selRes.empty())
      return false;

    sak = static_cast<unsigned char>(selRes[0]);
    if (sak & 0x04) {
      // Cascade tag: the first byte is a marker, not part of the UID.
      uid += sddRes.substr(1, 3);
      continue;
    }
    uid += sddRes.substr(0, 4);
    break;
  }
  if (uid.empty())
    return false;

  tag = PhRfidTag{};
  tag.uid = phRfidToHex(uid);
  tag.technology = PhRfidTechnology::Iso14443A;
  describeFromSak(sak, tag);
  _impl->selected = true;

  // A Type 2 tag knows its own size. Asking is one command and saves guessing
  // 16 pages for a 216-page tag, which would refuse most of its memory.
  if (sak == 0x00) {
    std::string version;
    if (chip.communicate(bytes({0x60}), kExchangeTimeout, version) &&
        version.size() >= 7) {
      const int pages =
          pagesFromVersion(static_cast<unsigned char>(version[6]));
      if (pages > 0)
        tag.layout.blockCount = pages;
    } else {
      // ⚠️ A plain Ultralight answers GET_VERSION with a NAK and then ignores
      // everything until it is selected again. Re-activate rather than leave
      // the tag deaf for the rest of the session.
      std::string sensAgain;
      chip.setProtocol(
          protocol({PhPort100Chipset::kAddCrc, 0, PhPort100Chipset::kCheckCrc,
                    0, PhPort100Chipset::kLastByteBitCount, 7}));
      chip.communicate(bytes({0x52}), kExchangeTimeout, sensAgain);
      chip.setProtocol(
          protocol({PhPort100Chipset::kAddCrc, 1, PhPort100Chipset::kCheckCrc,
                    1, PhPort100Chipset::kLastByteBitCount, 8}));
      for (int selectCommand : {0x93, 0x95, 0x97}) {
        std::string sddRes;
        chip.setProtocol(protocol(
            {PhPort100Chipset::kAddCrc, 0, PhPort100Chipset::kCheckCrc, 0}));
        if (!chip.communicate(bytes({selectCommand, 0x20}), kExchangeTimeout,
                              sddRes) ||
            sddRes.size() != 5)
          break;
        chip.setProtocol(protocol(
            {PhPort100Chipset::kAddCrc, 1, PhPort100Chipset::kCheckCrc, 1}));
        std::string selRes;
        if (!chip.communicate(bytes({selectCommand, 0x70}) + sddRes,
                              kExchangeTimeout, selRes) ||
            selRes.empty())
          break;
        if (!(static_cast<unsigned char>(selRes[0]) & 0x04))
          break;
      }
    }
  }
  if (!leaveActive)
    haltTypeA();
  return true;
}

void PhPort100Reader::haltTypeA() {
  if (!_impl->selected)
    return;
  // HLTA is not answered when it works -- silence is the acknowledgement -- so
  // there is nothing to check. What matters is the state the card is left in.
  std::string ignored;
  _impl->chipset->communicate(bytes({0x50, 0x00}), std::chrono::milliseconds(5),
                              ignored);
  _impl->selected = false;
}

bool PhPort100Reader::senseFeliCa(PhRfidTag &tag) {
  PhPort100Chipset &chip = *_impl->chipset;
  if (!chip.setRf("212F") || !chip.setProtocolDefaults())
    return false;
  if (!chip.setProtocol(protocol({PhPort100Chipset::kInitialGuardTime, 24})))
    return false;

  // SENSF_REQ, any system code, no request data. FeliCa frames carry their own
  // length byte, which counts itself.
  const std::string request = bytes({0x00, 0xFF, 0xFF, 0x01, 0x00});
  const std::string frame =
      bytes({static_cast<int>(request.size()) + 1}) + request;

  std::string response;
  if (!chip.communicate(frame, std::chrono::milliseconds(10), response))
    return false;
  if (response.size() < 18 ||
      static_cast<unsigned char>(response[0]) != response.size() ||
      static_cast<unsigned char>(response[1]) != 0x01)
    return false;

  tag = PhRfidTag{};
  tag.uid = phRfidToHex(response.substr(2, 8)); // IDm
  tag.technology = PhRfidTechnology::Felica;
  tag.cardType = "FeliCa";
  // Memory is reached through service codes, not block numbers, so the tag
  // reports none rather than a layout the block nodes could not honour.
  return true;
}

bool PhPort100Reader::senseTypeB(PhRfidTag &tag) {
  PhPort100Chipset &chip = *_impl->chipset;
  if (!chip.setRf("106B") || !chip.setProtocolDefaults())
    return false;
  // Type B frames are delimited by SOF/EOF rather than by parity, so the chip
  // has to be told to add and expect them.
  if (!chip.setProtocol(protocol(
          {PhPort100Chipset::kInitialGuardTime, 20, PhPort100Chipset::kAddSof,
           1, PhPort100Chipset::kCheckSof, 1, PhPort100Chipset::kAddEof, 1,
           PhPort100Chipset::kCheckEof, 1})))
    return false;

  // SENSB_REQ: all applications, no slots.
  std::string response;
  if (!chip.communicate(bytes({0x05, 0x00, 0x10}), kExchangeTimeout, response))
    return false;
  if (response.size() < 12 || static_cast<unsigned char>(response[0]) != 0x50)
    return false;

  tag = PhRfidTag{};
  // The PUPI. ⚠️ Many Type B cards (My Number among them) randomise it at every
  // activation, so it identifies the session, not the card -- a graph keying on
  // it will see a different "card" each time one is presented.
  tag.uid = phRfidToHex(response.substr(1, 4));
  tag.technology = PhRfidTechnology::Iso14443B;
  tag.cardType = "ISO14443B";
  // Its memory is reached with ISO7816 APDUs over ISO14443-4, not blocks.
  return true;
}

bool PhPort100Reader::waitInsertion(std::chrono::milliseconds timeout,
                                    PhRfidTag &tag) {
  if (!_impl->chipset || _impl->cardPresent)
    return false;
  if (!_impl->chipset->switchRf(true))
    return false;

  const auto deadline = std::chrono::steady_clock::now() + timeout;
  do {
    PhRfidTag found;
    if (activateTypeA(found, false) || senseTypeB(found) ||
        senseFeliCa(found)) {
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

  // Nothing there: leave the field off between polls rather than radiating for
  // the whole time a scene is open.
  _impl->chipset->switchRf(false);
  return false;
}

bool PhPort100Reader::waitRemoval(std::chrono::milliseconds timeout) {
  if (!_impl->chipset || !_impl->cardPresent)
    return false;

  const auto deadline = std::chrono::steady_clock::now() + timeout;
  do {
    PhRfidTag stillThere;
    bool present = false;
    switch (_impl->tag.technology) {
    case PhRfidTechnology::Felica:
      present = senseFeliCa(stillThere);
      break;
    case PhRfidTechnology::Iso14443B:
      present = senseTypeB(stillThere);
      break;
    default:
      present = activateTypeA(stillThere, false);
      break;
    }

    if (present) {
      _impl->misses = 0;
    } else if (++_impl->misses >= kMissesBeforeRemoval) {
      _impl->misses = 0;
      _impl->cardPresent = false;
      _impl->selected = false;
      _impl->chipset->switchRf(false);
      return true;
    }
    if (std::chrono::steady_clock::now() >= deadline)
      break;
    std::this_thread::sleep_for(kPollInterval);
  } while (std::chrono::steady_clock::now() < deadline);
  return false;
}

bool PhPort100Reader::readBlocks(int block, int count,
                                 const PhRfidKeyBytes &key, std::string &out) {
  (void)key;
  if (!_impl->chipset || !_impl->cardPresent || block < 0 || count <= 0)
    return false;
  if (_impl->tag.layout.blockSize != 4) {
    // Mifare Classic needs Crypto1, which this chip does not do. Saying so is
    // more use than a read that fails with nothing to point at.
    PH_LOG_WARN("port100: {} cannot be read by this chip (Crypto1)",
                _impl->tag.cardType);
    return false;
  }

  // Every activation leaves the tag selected, and the removal poll re-activates
  // it -- so a read starts from a known state without carrying any across.
  PhRfidTag ignored;
  if (!activateTypeA(ignored, true))
    return false;

  // READ returns four pages at a time whatever is asked, so pages are taken in
  // fours and the surplus trimmed.
  std::string collected;
  for (int at = block; at < block + count; at += 4) {
    std::string page;
    if (!_impl->chipset->communicate(bytes({0x30, at}),
                                     std::chrono::milliseconds(100), page) ||
        page.size() < 16)
      return false;
    collected += page.substr(0, 16);
  }
  out = collected.substr(0, static_cast<size_t>(count) * 4);
  return true;
}

bool PhPort100Reader::writeBlocks(int block, const std::string &data,
                                  const PhRfidKeyBytes &key) {
  (void)key;
  if (!_impl->chipset || !_impl->cardPresent || block < 0 || data.empty())
    return false;
  if (_impl->tag.layout.blockSize != 4 || data.size() % 4 != 0)
    return false;

  PhRfidTag ignored;
  if (!activateTypeA(ignored, true))
    return false;

  // ⚠️ A Type 2 tag answers WRITE with a 4-bit ACK, not a CRC-protected frame,
  // so the chip has to be told not to check one -- otherwise a successful write
  // comes back as a CRC error.
  for (size_t i = 0; i < data.size(); i += 4) {
    const int page = block + static_cast<int>(i / 4);
    std::string command = bytes({0xA2, page});
    command += data.substr(i, 4);

    if (!_impl->chipset->setProtocol(
            protocol({PhPort100Chipset::kCheckCrc, 0})))
      return false;
    std::string ack;
    const bool sent = _impl->chipset->communicate(
        command, std::chrono::milliseconds(100), ack);
    _impl->chipset->setProtocol(protocol({PhPort100Chipset::kCheckCrc, 1}));
    if (!sent || ack.empty() ||
        (static_cast<unsigned char>(ack[0]) & 0x0F) != 0x0A)
      return false;
  }
  return true;
}
