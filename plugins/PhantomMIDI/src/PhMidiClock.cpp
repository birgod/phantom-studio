#include "PhMidiClock.hpp"

#include <algorithm>
#include <cmath>

// ── Heard ──────────────────────────────────────────────────────────────────

void PhMidiClockReader::reset() {
  _arrival.reset();
  _tick = 0;
  _running = false;
}

std::optional<PhMidiClockReader::Reading>
PhMidiClockReader::take(const uint8_t *bytes, size_t size, int64_t arrivalNs) {
  if (size == 0)
    return std::nullopt;
  Reading reading;
  reading.timeNs = arrivalNs;
  switch (bytes[0]) {
  case 0xF8: {
    // Many go on sending these while they stand still, which is how the tempo
    // is known before the first beat.
    const int64_t at = _arrival.note(arrivalNs);
    const double tempo = _arrival.rateHz() * 60.0 / kTicks;
    if (!_running)
      return std::nullopt;
    const int64_t tick = _tick++;
    if (tempo <= 0.0)
      return std::nullopt;
    reading.quarter = static_cast<double>(tick) / kTicks;
    reading.tempo = tempo;
    reading.timeNs = at;
    return reading;
  }
  case 0xFA: // from the beginning, with the next tick
    _tick = 0;
    _running = true;
    reading.what = Reading::What::Moved;
    return reading;
  case 0xFB: // from where it is
    _running = true;
    return std::nullopt;
  case 0xFC:
    _running = false;
    reading.what = Reading::What::Stopped;
    return reading;
  case 0xF2: // in sixteenths
    if (size < 3)
      return std::nullopt;
    _tick = static_cast<int64_t>((bytes[1] & 0x7F) | (bytes[2] & 0x7F) << 7) *
            kTicks / 4;
    reading.what = Reading::What::Moved;
    reading.quarter = static_cast<double>(_tick) / kTicks;
    return reading;
  default:
    return std::nullopt;
  }
}

// ── Said ───────────────────────────────────────────────────────────────────

std::vector<std::vector<uint8_t>> PhMidiClockWriter::update(bool playing,
                                                            double quarter) {
  std::vector<std::vector<uint8_t>> out;
  const double ticks = quarter * PhMidiClockReader::kTicks;
  // Back, or on by more than a look at it can be late.
  const bool jumped =
      _playing && playing && (quarter < _last - 0.02 || quarter > _last + 1.0);
  if (_playing && (!playing || jumped)) {
    out.push_back({0xFC});
    _playing = false;
  }
  if (playing && !_playing) {
    // Only a sixteenth can be gone to: the next, if it is between two.
    const auto sixteenth = static_cast<int64_t>(std::ceil(
        std::max(0.0, ticks - 0.5) * 4.0 / PhMidiClockReader::kTicks));
    const auto place = static_cast<int>(std::min<int64_t>(sixteenth, 16383));
    if (place == 0) {
      out.push_back({0xFA});
    } else {
      out.push_back({0xF2, static_cast<uint8_t>(place & 0x7F),
                     static_cast<uint8_t>(place >> 7)});
      out.push_back({0xFB});
    }
    _tick = sixteenth * PhMidiClockReader::kTicks / 4;
    _playing = true;
  }
  if (_playing)
    for (; static_cast<double>(_tick) <= ticks + 1e-6; ++_tick)
      out.push_back({0xF8});
  _last = quarter;
  return out;
}

namespace {

// The rate as timecode over MIDI knows it.
int rateBits(const PhTimecode &label) {
  switch (label.nominalFps()) {
  case 24:
    return 0;
  case 25:
    return 1;
  default:
    return label.isDropFrame() ? 2 : 3;
  }
}

double fpsOf(const PhTimecode &label) { return label.ratio().toFps(); }

} // namespace

double PhMidiTimecodeWriter::piecesAt(int64_t timeNs) const {
  return (static_cast<double>(_label.toFrameNumber()) +
          static_cast<double>(timeNs - _anchorNs) * 1e-9 * fpsOf(_label)) *
         4.0;
}

void PhMidiTimecodeWriter::follow(const PhTimecode &label, bool running,
                                  int64_t timeNs) {
  if (!label.isValid() || label.nominalFps() > 30)
    return;
  // Where it would have come to by itself is no news.
  const bool same =
      _told && running == _running && fpsOf(label) == fpsOf(_label) &&
      std::abs(piecesAt(running ? timeNs : _anchorNs) -
               static_cast<double>(label.toFrameNumber()) * 4.0) < 6.0;
  if (same)
    return;
  _label = label;
  _anchorNs = timeNs;
  _running = running;
  _told = true;
  _locate = true;
}

std::vector<std::vector<uint8_t>> PhMidiTimecodeWriter::update(int64_t timeNs) {
  std::vector<std::vector<uint8_t>> out;
  if (!_told)
    return out;
  if (_locate) {
    _locate = false;
    out.push_back({0xF0, 0x7F, 0x7F, 0x01, 0x01,
                   static_cast<uint8_t>(rateBits(_label) << 5 | _label.hours()),
                   static_cast<uint8_t>(_label.minutes()),
                   static_cast<uint8_t>(_label.seconds()),
                   static_cast<uint8_t>(_label.frames()), 0xF7});
    // A set of pieces is of an even frame, and begins on it.
    _piece = static_cast<int64_t>(std::ceil(piecesAt(_anchorNs) / 8.0)) * 8;
  }
  if (!_running)
    return out;
  const double now = piecesAt(timeNs);
  // Held up for long, it goes on with the set after.
  if (now - static_cast<double>(_piece) > 64.0)
    _piece = static_cast<int64_t>(std::ceil(now / 8.0)) * 8;
  for (; static_cast<double>(_piece) <= now; ++_piece) {
    const PhTimecode label = PhTimecode::fromFrameNumber(
        _piece / 8 * 2, _label.rate(), _label.dropFrame());
    const auto part = static_cast<int>(_piece % 8);
    const int values[4] = {label.frames(), label.seconds(), label.minutes(),
                           rateBits(label) << 5 | label.hours()};
    const int value = values[part / 2];
    out.push_back(
        {0xF1, static_cast<uint8_t>(part << 4 |
                                    (part % 2 ? value >> 4 : value & 15))});
  }
  return out;
}
