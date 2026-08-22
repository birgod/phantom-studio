#pragma once

#include <string>

// Shared RFID value types. Header-only so the raw reader handles (in provider
// plugins), the mock provider, the engine subsystem (PhRfidServer) and the
// graph nodes all share one vocabulary -- the same split PhSerial.hpp and
// PhPeripheral.hpp use.

// The air interface a tag speaks. Not the card product: a Mifare Classic and an
// NTAG are both Iso14443A, and telling them apart is what `cardType` is for.
enum class PhRfidTechnology {
  Unknown,
  Iso14443A,
  Iso14443B,
  Iso15693,
  Felica,
  LowFrequency, // 125 kHz (EM4102 / HID Prox): UID only, no memory
};

// What a key opens. A card family may accept several kinds, so the kind travels
// with the key rather than being derived from the tag.
enum class PhRfidKeyKind {
  None,
  MifareA,
  MifareB,
  NtagPassword,
  DesFireAes,
};

// A key as authored on a node: it names an entry in the RFID settings, never
// the bytes. Scenes are committed, so a key in a node property would be a key
// in the repository.
struct PhRfidKey {
  PhRfidKeyKind kind = PhRfidKeyKind::MifareA;
  std::string name; // empty = the factory default key (not a secret)

  bool operator==(const PhRfidKey &) const = default;
};

// A key after PhRfidServer has resolved the name against the settings. This is
// what crosses into a provider; it never reaches a scene file.
struct PhRfidKeyBytes {
  PhRfidKeyKind kind = PhRfidKeyKind::MifareA;
  std::string bytes; // empty = the factory default for `kind`

  bool operator==(const PhRfidKeyBytes &) const = default;
};

// How a tag's memory is addressed. `blocksPerSector` is 0 when the card has no
// sector concept (Ultralight / NTAG pages); a zeroed layout means the tag
// exposes no block memory at all (a 125 kHz tag, or a card the provider can
// only read the UID of).
struct PhRfidBlockLayout {
  int blockCount = 0;
  int blockSize = 0;       // Classic 16, Ultralight / NTAG 4
  int blocksPerSector = 0; // 0 = no sectors

  bool operator==(const PhRfidBlockLayout &) const = default;
};

// A tag in the field.
struct PhRfidTag {
  // Uppercase hex, no separators, in the order the card transmits. Providers
  // normalise into this one form -- readers disagree about byte order and
  // separators, and a graph comparing UIDs must not have to know which reader
  // produced them.
  std::string uid;
  PhRfidTechnology technology = PhRfidTechnology::Unknown;
  std::string cardType; // provider vocabulary: "Mifare1K" / "NTAG215"
  PhRfidBlockLayout layout;

  bool operator==(const PhRfidTag &) const = default;
};

// One reader. `id` is provider-local as a provider reports it; PhRfidServer
// qualifies it with the provider name ("logicalaccess:ACS ACR122U 00 00") and
// splits it again on the way back, so a provider never composes or parses the
// prefix.
struct PhRfidReaderInfo {
  std::string id;
  std::string name;     // human name for the editor dropdown
  std::string provider; // filled in by PhRfidServer

  bool operator==(const PhRfidReaderInfo &) const = default;
};

// Bytes <-> the uppercase hex form above. Providers and nodes both need this,
// and a second spelling of it is a second answer to "is this the same tag".
inline std::string phRfidToHex(const std::string &bytes) {
  static constexpr char kDigits[] = "0123456789ABCDEF";
  std::string hex;
  hex.reserve(bytes.size() * 2);
  for (unsigned char byte : bytes) {
    hex.push_back(kDigits[byte >> 4]);
    hex.push_back(kDigits[byte & 0x0F]);
  }
  return hex;
}

inline bool phRfidFromHex(const std::string &hex, std::string &bytes) {
  if (hex.size() % 2 != 0)
    return false;
  std::string out;
  out.reserve(hex.size() / 2);
  for (size_t i = 0; i < hex.size(); i += 2) {
    int value = 0;
    for (int half = 0; half < 2; ++half) {
      const char c = hex[i + half];
      int digit;
      if (c >= '0' && c <= '9')
        digit = c - '0';
      else if (c >= 'a' && c <= 'f')
        digit = c - 'a' + 10;
      else if (c >= 'A' && c <= 'F')
        digit = c - 'A' + 10;
      else
        return false;
      value = value * 16 + digit;
    }
    out.push_back(static_cast<char>(value));
  }
  bytes = std::move(out);
  return true;
}
