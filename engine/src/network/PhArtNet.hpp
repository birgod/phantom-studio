#pragma once

#include "core/PhTimecode.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <optional>
#include <string>

// Art-Net (Artistic Licence, protocol 14): what lighting consoles and media
// servers speak over UDP. Only what a timecode needs is here -- OpTimeCode, a
// frame's label sent once per frame, usually broadcast.

inline constexpr uint16_t kArtNetPort = 6454;

struct PhArtNetTimecode {
  PhTimecode timecode; // at 24, 25, 29.97 drop-frame or 30
  uint8_t stream = 0;  // which of several timecodes on one network (Art-Net 4)
};

// An OpTimeCode packet. Art-Net has four rates; 23.976 goes as 24 and 29.97
// non-drop as 30 (their labels are the same).
PH_API std::string phArtNetTimecodePacket(const PhTimecode &timecode,
                                          uint8_t stream = 0);
// The timecode in a packet; empty when it is not an OpTimeCode or a field is
// out of range.
PH_API std::optional<PhArtNetTimecode>
phArtNetParseTimecode(const std::string &packet);
