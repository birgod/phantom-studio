#include "PhMidiTimecode.hpp"

namespace {

// `hours` carries the rate in bits 5 and 6. Its "30 drop" is 29.97's.
std::optional<PhTimecode> labelOf(int hours, int minutes, int seconds,
                                  int frames) {
  static constexpr PhTimecodeRate kRates[4] = {
      PhTimecodeRate::Fps_24, PhTimecodeRate::Fps_25,
      PhTimecodeRate::Fps_2997_Drop, PhTimecodeRate::Fps_30};
  const PhTimecodeRate rate = kRates[hours >> 5 & 3];
  const PhTimecode label(hours & 0x1F, minutes, seconds, frames,
                         phTimecodeFrameRate(rate), phTimecodeDropFrame(rate));
  if (!label.isValid())
    return std::nullopt;
  return label;
}

} // namespace

std::optional<PhMidiTimecodeReader::Reading>
PhMidiTimecodeReader::quarterFrame(uint8_t data, int64_t timeNs) {
  const int piece = data >> 4 & 7;
  const int direction = _run == 0                    ? 0
                        : piece == ((_last + 1) & 7) ? 1
                        : piece == ((_last + 7) & 7) ? -1
                                                     : 0;
  if (direction == 0)
    _run = 1; // the first, or some were lost
  else if (_run > 1 && direction != _direction)
    _run = 2; // it turned round: the one before counts
  else
    ++_run;
  _direction = direction;
  _last = piece;
  _pieces[piece] = data & 0x0F;
  if (piece == 0)
    _zeroNs = timeNs;

  // The last of a set, with the other seven right before it.
  if (_run < 8 || piece != (direction > 0 ? 7 : 0))
    return std::nullopt;
  const auto &p = _pieces;
  const auto label = labelOf(p[6] | p[7] << 4, p[4] | p[5] << 4,
                             p[2] | p[3] << 4, p[0] | p[1] << 4);
  if (!label)
    return std::nullopt;
  return Reading{*label, _zeroNs, direction < 0};
}

std::optional<PhTimecode> PhMidiTimecodeReader::fullFrame(const uint8_t *bytes,
                                                          size_t size) {
  // F0 7F <device> 01 01 hh mm ss ff F7
  if (size != 10 || bytes[0] != 0xF0 || bytes[1] != 0x7F || bytes[3] != 0x01 ||
      bytes[4] != 0x01 || bytes[9] != 0xF7)
    return std::nullopt;
  return labelOf(bytes[5], bytes[6], bytes[7], bytes[8]);
}
