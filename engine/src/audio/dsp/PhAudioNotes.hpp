#pragma once

#include "audio/dsp/PhAudioEvents.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>

// What the processors that play notes have in common. Realtime-safe.

// Events that are still to come, by the frame of the mix they are to happen at:
// the ends of the notes that are on, mostly. In frames, so that a note ends
// though the music has stopped.
class PhAudioEventQueue {
private:
  struct Entry {
    int64_t frame = 0;
    PhAudioEvent event;
  };
  std::array<Entry, 256> _entries;
  size_t _count = 0;

public:
  bool isEmpty() const { return _count == 0; }

  // False when there is no room.
  bool add(const PhAudioEvent &event, int64_t frame) {
    if (_count == _entries.size())
      return false;
    _entries[_count++] = {frame, event};
    return true;
  }

  // What happens in the block that begins at `begin`.
  void run(int64_t begin, int frames, PhAudioEventList &out) {
    size_t kept = 0;
    for (size_t i = 0; i < _count; ++i) {
      Entry &entry = _entries[i];
      if (entry.frame >= begin + frames) {
        _entries[kept++] = entry;
        continue;
      }
      entry.event.offset =
          static_cast<int>(std::max<int64_t>(0, entry.frame - begin));
      out.add(entry.event);
    }
    _count = kept;
  }

  // The notes end now, and what had not begun does not.
  void end(int offset, PhAudioEventList &out) {
    for (size_t i = 0; i < _count; ++i)
      if (_entries[i].event.type == PhAudioEventType::NoteOff) {
        _entries[i].event.offset = offset;
        out.add(_entries[i].event);
      }
    _count = 0;
  }
};

// Goes along the lines of a grid of even steps, laid from the beginning of the
// music: each line once, whatever the blocks are and however the tempo moves.
class PhAudioGrid {
private:
  double _to = 0.0; // how far it has been
  uint32_t _jumps = 0;
  bool _running = false;

public:
  // Whether the music has stopped, or is somewhere else, since the last block.
  bool isBroken(const PhAudioTransport &transport) const {
    return _running && (!transport.playing || transport.jumps != _jumps);
  }

  // `each(line, offset)`, for every line in the block. Every second one is
  // `swing` of a step late.
  template <typename Each>
  void walk(const PhAudioTransport &transport, int frames, double step,
            double swing, Each &&each) {
    if (!transport.playing || step <= 0.0 || transport.perFrame <= 0.0) {
      _running = false;
      return;
    }
    if (!_running || _jumps != transport.jumps)
      _to = std::max(transport.start, transport.quarter);
    _running = true;
    _jumps = transport.jumps;

    // A line that is a rounding error away from a block's edge is on it.
    constexpr double kHair = 1e-7;
    const double from = _to;
    const double to =
        std::max(from, transport.quarter + transport.perFrame * frames);
    _to = to;
    for (auto line = static_cast<int64_t>(std::ceil((from - kHair) / step)) - 1;
         ; ++line) {
      if (line < 0)
        continue;
      if (static_cast<double>(line) * step >= to - kHair)
        break;
      const double at =
          (static_cast<double>(line) + (line % 2 != 0 ? swing : 0.0)) * step;
      if (at < from - kHair || at >= to - kHair)
        continue;
      each(line, std::clamp(static_cast<int>(std::lround(
                                (at - transport.quarter) / transport.perFrame)),
                            0, frames - 1));
    }
  }
};

// Chance, the same each time from the same beginning.
class PhAudioDice {
private:
  uint32_t _state = 0x9e3779b9u;

public:
  // 0 to 1, without 1.
  float roll() {
    _state ^= _state << 13;
    _state ^= _state >> 17;
    _state ^= _state << 5;
    return static_cast<float>(_state >> 8) * 0x1p-24f;
  }
};

// Events from one thread to others, with the frame of the mix they are of: into
// the audio thread from a graph or a keyboard, or out of it. One writes; each
// that reads keeps its own place, so that a patch on two buses is played twice.
// Nobody waits: one that is too far behind goes on with what is still there.
class PhAudioEventLog {
public:
  static constexpr uint64_t kRoom = 512;

private:
  struct Slot {
    std::atomic<uint64_t> number{0}; // which it is, from 1; 0 while written
    std::atomic<int64_t> frame{0};
    std::atomic<uint64_t> what{0};
    std::atomic<uint64_t> note{0};
  };
  std::array<Slot, kRoom> _slots;
  std::atomic<uint64_t> _count{0};

public:
  // The place after the last: where one that begins to read now does.
  uint64_t end() const { return _count.load(); }

  void add(const PhAudioEvent &event, int64_t frame) {
    const uint64_t at = _count.load();
    Slot &slot = _slots[at % kRoom];
    slot.number.store(0);
    slot.frame.store(frame);
    slot.what.store(
        static_cast<uint64_t>(event.type) |
        static_cast<uint64_t>(static_cast<uint16_t>(event.channel)) << 16 |
        static_cast<uint64_t>(static_cast<uint16_t>(event.number)) << 32);
    slot.note.store(static_cast<uint64_t>(event.note) |
                    static_cast<uint64_t>(std::bit_cast<uint32_t>(event.value))
                        << 32);
    slot.number.store(at + 1);
    _count.store(at + 1);
  }

  // The one at `place`, which moves on. False when there is none yet.
  bool read(uint64_t &place, PhAudioEvent &event, int64_t &frame) const {
    for (;;) {
      const uint64_t count = _count.load();
      if (place >= count)
        return false;
      if (count - place > kRoom)
        place = count - kRoom;
      const Slot &slot = _slots[place % kRoom];
      const uint64_t number = slot.number.load();
      const int64_t at = slot.frame.load();
      const uint64_t what = slot.what.load();
      const uint64_t note = slot.note.load();
      const bool whole = number == place + 1 && slot.number.load() == number;
      ++place;
      if (!whole)
        continue; // written over meanwhile
      frame = at;
      event = PhAudioEvent();
      event.type = static_cast<PhAudioEventType>(what & 0xff);
      event.channel = static_cast<int16_t>(what >> 16 & 0xffff);
      event.number = static_cast<int16_t>(what >> 32 & 0xffff);
      event.note = static_cast<uint32_t>(note);
      event.value = std::bit_cast<float>(static_cast<uint32_t>(note >> 32));
      return true;
    }
  }
};
