#pragma once

#include <device/rfid/PhRfid.hpp>

#include <cstdint>
#include <string>

// What every driver here has to know about ISO14443A cards, as opposed to
// about its own chip. The Port-100 and the MFRC522 run the activation
// differently -- one exchanges whole frames, the other drives a FIFO -- but
// they both end up holding a SAK byte and having to say what it means.

// Fill in `cardType` and `layout` from the SAK the selection returned. The
// table is short because it only has to name what these drivers can then do.
void phDescribeIso14443aCard(uint8_t sak, PhRfidTag &tag);

// Total pages, from the storage-size byte a Type 2 GET_VERSION reports. Zero
// when the value is not one of the known parts, which leaves the caller's
// smallest assumption standing.
int phType2PageCount(uint8_t storageSize);

// Six bytes for Crypto1, from a key the server resolved.
//
// An empty key means the factory default -- FF FF FF FF FF FF, which is not a
// secret and so is deliberately not stored anywhere. Every backend that can
// authenticate has to materialise it, because "no key was set" and "the key is
// six 0xFF bytes" are the same situation to a card and different ones to the
// settings.
std::string phRfidClassicKey(const PhRfidKeyBytes &key);

// Consecutive empty polls before a card counts as gone.
//
// ⚠️ One miss is not a departure. RF is noisy and a card that flickers out for
// a single poll would otherwise be reported as removed and then immediately
// rediscovered, over and over -- which is exactly what a graph sees as an
// endless stream of detected/removed pulses.
inline constexpr int kRfidMissesBeforeRemoval = 3;
