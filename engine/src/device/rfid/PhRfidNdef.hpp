#pragma once

#include "reflection/PhApi.hpp"

#include <cstddef>
#include <string>
#include <vector>

// NDEF: the one data model that crosses card families.
//
// It sits in the engine rather than in a backend because it is a *format* on
// top of block access, not a device capability -- so a provider that implements
// readBlocks() gets the NDEF nodes with no work of its own, whether the blocks
// come from a USB reader or from an MFRC522 on SPI.
//
// Type 2 (Ultralight / NTAG) is what is decoded here: 4-byte pages, a
// capability container in page 3, and a TLV area from page 4. Type 4 (DESFire)
// reaches the same records over ISO7816 and belongs to the provider that speaks
// APDUs. Mifare Classic needs the MAD sector decoded first and is out of scope
// -- Classic is addressed as blocks.

enum class PhNdefKind {
  Empty,
  Text,
  Uri,
  Mime,
  External,
  Unknown,
};

struct PhNdefRecord {
  PhNdefKind kind = PhNdefKind::Unknown;
  std::string type;    // "T" / "U" / "text/plain" / "com.example:thing"
  std::string id;      // usually empty
  std::string payload; // as it sits on the card

  bool operator==(const PhNdefRecord &) const = default;
};

struct PhNdefMessage {
  std::vector<PhNdefRecord> records;

  bool operator==(const PhNdefMessage &) const = default;
};

// Payload <-> the forms a graph actually wants. Decoding is the only part that
// differs per record type, so it lives here instead of in every caller.
PH_API std::string phNdefText(const PhNdefRecord &record);     // "" unless Text
PH_API std::string phNdefLanguage(const PhNdefRecord &record); // "" unless Text
PH_API std::string phNdefUri(const PhNdefRecord &record);      // "" unless Uri
PH_API PhNdefRecord phNdefMakeText(const std::string &text,
                                   const std::string &language = "en");
PH_API PhNdefRecord phNdefMakeUri(const std::string &uri);

// A bare NDEF message (no TLV, no tag memory around it).
PH_API bool phNdefParseMessage(const std::string &bytes,
                               PhNdefMessage &message);
PH_API std::string phNdefBuildMessage(const PhNdefMessage &message);

// Type 2 tag memory, from page 0. False when the capability container says the
// tag is not NDEF-formatted, or no NDEF TLV is present.
PH_API bool phNdefParseType2(const std::string &memory, PhNdefMessage &message);
// The bytes to write from the first user page on (TLV wrapped, terminated).
PH_API std::string phNdefBuildType2(const PhNdefMessage &message);

// Type 2 geometry. The user area begins at page 4; page 3 is the capability
// container, whose first byte is the NDEF magic number.
inline constexpr int phNdefType2UserPage = 4;
inline constexpr size_t phNdefType2UserOffset = 16;
inline constexpr unsigned char phNdefType2Magic = 0xE1;
