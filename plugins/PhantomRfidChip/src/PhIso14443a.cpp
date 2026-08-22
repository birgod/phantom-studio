#include "PhIso14443a.hpp"

void phDescribeIso14443aCard(uint8_t sak, PhRfidTag &tag) {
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

int phType2PageCount(uint8_t storageSize) {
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

std::string phRfidClassicKey(const PhRfidKeyBytes &key) {
  if (key.bytes.size() == 6)
    return key.bytes;
  return std::string(6, static_cast<char>(0xFF));
}
