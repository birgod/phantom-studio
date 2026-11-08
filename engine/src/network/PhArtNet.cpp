#include "PhArtNet.hpp"

namespace {
constexpr char kId[8] = {'A', 'r', 't', '-', 'N', 'e', 't', '\0'};
constexpr uint16_t kOpTimeCode = 0x9700;
constexpr uint8_t kProtocol = 14;
constexpr size_t kSize = 19;

// Art-Net's rate types: 0 Film, 1 EBU, 2 DF, 3 SMPTE.
uint8_t typeOf(const PhTimecode &tc) {
  switch (tc.nominalFps()) {
  case 24:
    return 0;
  case 25:
    return 1;
  default:
    return tc.isDropFrame() ? 2 : 3;
  }
}
} // namespace

std::string phArtNetTimecodePacket(const PhTimecode &tc, uint8_t stream) {
  std::string packet(kSize, '\0');
  std::copy(std::begin(kId), std::end(kId), packet.begin());
  packet[8] = static_cast<char>(kOpTimeCode & 0xFF); // little endian
  packet[9] = static_cast<char>(kOpTimeCode >> 8);
  packet[10] = 0; // protocol, big endian
  packet[11] = static_cast<char>(kProtocol);
  packet[12] = 0; // filler
  packet[13] = static_cast<char>(stream);
  packet[14] = static_cast<char>(tc.frames());
  packet[15] = static_cast<char>(tc.seconds());
  packet[16] = static_cast<char>(tc.minutes());
  packet[17] = static_cast<char>(tc.hours());
  packet[18] = static_cast<char>(typeOf(tc));
  return packet;
}

std::optional<PhArtNetTimecode>
phArtNetParseTimecode(const std::string &packet) {
  if (packet.size() < kSize || !std::equal(std::begin(kId), std::end(kId),
                                           packet.begin()))
    return std::nullopt;
  const auto byte = [&](size_t i) { return static_cast<uint8_t>(packet[i]); };
  if ((byte(8) | byte(9) << 8) != kOpTimeCode)
    return std::nullopt;
  static constexpr PhTimecodeRate kRates[4] = {
      PhTimecodeRate::Fps_24, PhTimecodeRate::Fps_25,
      PhTimecodeRate::Fps_2997_Drop, PhTimecodeRate::Fps_30};
  if (byte(18) > 3)
    return std::nullopt;
  const PhTimecodeRate rate = kRates[byte(18)];
  PhArtNetTimecode out;
  out.stream = byte(13);
  out.timecode = PhTimecode(byte(17), byte(16), byte(15), byte(14),
                            phTimecodeFrameRate(rate),
                            phTimecodeDropFrame(rate));
  if (!out.timecode.isValid())
    return std::nullopt;
  return out;
}
