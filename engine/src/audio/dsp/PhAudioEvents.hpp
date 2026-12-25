#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

// What is played: a note begins or ends, a knob moves. It happens at a sample,
// not at a block and not at a frame of the picture.
enum class PhAudioEventType : uint8_t {
  NoteOn,
  NoteOff,
  Control,   // number: which knob; value: 0 to 1
  PitchBend, // value: -1 to 1
  Pressure,  // value: 0 to 1; of one note when `note` is not 0
  Silence,   // every note that is on ends
  Program,   // number: which sound an instrument is to have
};

struct PhAudioEvent {
  int offset = 0; // samples into the block
  PhAudioEventType type = PhAudioEventType::NoteOn;
  int16_t channel = 1; // 1 to 16
  int16_t number = 60; // the key: 60 is middle C
  // Which note: the same from its beginning to its end, and no other's. Two of
  // one key at once are two notes.
  uint32_t note = 0;
  float value = 0.0f; // of a note, how hard: 0 to 1
};

// A name for a note, from any thread. Never 0.
inline uint32_t phNextNote() {
  static std::atomic<uint32_t> last{0};
  uint32_t note = last.fetch_add(1, std::memory_order_relaxed) + 1;
  if (note == 0)
    note = last.fetch_add(1, std::memory_order_relaxed) + 1;
  return note;
}

// The events of one block, in the order they happen. Of a fixed size: what
// there is no room for is left out, and counted. Ends have room of their own, a
// note that is not told to stop being worse than one that is not heard.
class PhAudioEventList {
public:
  static constexpr size_t kRoom = 256;
  static constexpr size_t kRoomForEnds = 64;

private:
  std::array<PhAudioEvent, kRoom> _events;
  size_t _count = 0;
  uint32_t _dropped = 0;

  static bool isEnd(const PhAudioEvent &event) {
    return event.type == PhAudioEventType::NoteOff ||
           event.type == PhAudioEventType::Silence;
  }

  bool hasRoomFor(const PhAudioEvent &event) {
    if (_count < (isEnd(event) ? kRoom : kRoom - kRoomForEnds))
      return true;
    ++_dropped;
    return false;
  }

public:
  void clear() { _count = 0; }
  size_t size() const { return _count; }
  bool isEmpty() const { return _count == 0; }
  const PhAudioEvent *begin() const { return _events.data(); }
  const PhAudioEvent *end() const { return _events.data() + _count; }
  const PhAudioEvent &operator[](size_t index) const { return _events[index]; }
  uint32_t dropped() const { return _dropped; }

  // Put where it belongs. At one sample the notes that end come before those
  // that begin, so that a key played again is let go of first; a note that ends
  // as it begins ends after.
  void add(const PhAudioEvent &event) {
    if (!hasRoomFor(event))
      return;
    size_t at = _count;
    while (at > 0 &&
           (_events[at - 1].offset > event.offset ||
            (_events[at - 1].offset == event.offset && isEnd(event) &&
             !isEnd(_events[at - 1]) && _events[at - 1].note != event.note)))
      --at;
    std::copy_backward(_events.begin() + static_cast<std::ptrdiff_t>(at),
                       _events.begin() + static_cast<std::ptrdiff_t>(_count),
                       _events.begin() +
                           static_cast<std::ptrdiff_t>(_count + 1));
    _events[at] = event;
    ++_count;
  }
  void add(const PhAudioEventList &others) {
    // After all there is, they stay in the order they have.
    const bool follows =
        others._count > 0 &&
        (_count == 0 || _events[_count - 1].offset < others._events[0].offset);
    for (const PhAudioEvent &event : others)
      if (follows)
        append(event);
      else
        add(event);
  }
  // Put after those of its sample: of what is already in order, the order is
  // what it means.
  void append(const PhAudioEvent &event) {
    if (_count > 0 && _events[_count - 1].offset > event.offset) {
      add(event);
      return;
    }
    if (hasRoomFor(event))
      _events[_count++] = event;
  }
};

// Where the music is as a block begins. Counted in quarter notes, whatever the
// time signature: a tempo is how many of them there are in a minute.
struct PhAudioTransport {
  bool playing = false;
  double quarter = 0.0; // at the first frame; before `start` until it starts
  double start = 0.0;   // nothing before this is played
  double perFrame = 0.0;
  double bar = 4.0;   // quarters in one
  uint32_t jumps = 0; // changes when it goes somewhere it does not lead to
  int64_t frame = 0;  // of the mix (PhAudioServer::mixFrame)
  // How many quarters the tempo has counted by the first frame, whether the
  // music plays or not (PhMusicalClock::counted).
  double counted = 0.0;
  // The keys the music is in, a bit each from C on (PhMusicalClock::setKey);
  // all of them when nobody says.
  uint16_t keys = 0xfff;

  // The same, `frames` later.
  PhAudioTransport after(int frames) const {
    PhAudioTransport later = *this;
    later.frame += frames;
    later.counted += perFrame * frames;
    if (playing)
      later.quarter += perFrame * frames;
    return later;
  }
  // What is heard now of sound that is `frames` late: the block is the same
  // one, and the music in it is what was played then.
  PhAudioTransport heardLate(int frames) const {
    PhAudioTransport then = *this;
    if (playing)
      then.quarter -= perFrame * frames;
    return then;
  }
};
