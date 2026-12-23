#include "audio/plugin/PhAudioPluginMidi.hpp"

#include <algorithm>
#include <cmath>

namespace {

uint8_t seven(float value) {
  return static_cast<uint8_t>(
      std::lround(std::clamp(value, 0.0f, 1.0f) * 127.0f));
}

} // namespace

int phMidiOfEvent(const PhAudioEvent &event, uint8_t (&bytes)[3]) {
  const auto status = [&](int kind) {
    bytes[0] = static_cast<uint8_t>(
        kind | (std::clamp<int>(event.channel, 1, 16) - 1));
  };
  const auto number =
      static_cast<uint8_t>(std::clamp<int>(event.number, 0, 127));
  switch (event.type) {
  case PhAudioEventType::NoteOn:
    status(0x90);
    bytes[1] = number;
    bytes[2] = std::max<uint8_t>(seven(event.value), 1); // 0 would end it
    return 3;
  case PhAudioEventType::NoteOff:
    status(0x80);
    bytes[1] = number;
    bytes[2] = 64;
    return 3;
  case PhAudioEventType::Control:
    if (event.number < 0 || event.number > 127)
      return 0;
    status(0xb0);
    bytes[1] = number;
    bytes[2] = seven(event.value);
    return 3;
  case PhAudioEventType::PitchBend: {
    status(0xe0);
    const int bend = std::clamp(
        static_cast<int>(std::lround((event.value + 1.0f) * 8192.0f)), 0,
        16383);
    bytes[1] = static_cast<uint8_t>(bend & 0x7f);
    bytes[2] = static_cast<uint8_t>(bend >> 7);
    return 3;
  }
  case PhAudioEventType::Pressure:
    if (event.note != 0) {
      status(0xa0);
      bytes[1] = number;
      bytes[2] = seven(event.value);
      return 3;
    }
    status(0xd0);
    bytes[1] = seven(event.value);
    bytes[2] = 0;
    return 2;
  case PhAudioEventType::Silence:
    status(0xb0);
    bytes[1] = 123; // all notes off
    bytes[2] = 0;
    return 3;
  case PhAudioEventType::Program:
    status(0xc0);
    bytes[1] = number;
    bytes[2] = 0;
    return 2;
  }
  return 0;
}

void PhAudioPluginPlayed::begin(PhAudioEventList *to, int offset, int channel,
                                int key, float velocity) {
  if (!to || channel < 0 || channel > 15 || key < 0 || key > 127)
    return;
  end(to, offset, channel, key); // the same key again
  PhAudioEvent event;
  event.offset = offset;
  event.channel = static_cast<int16_t>(channel + 1);
  event.number = static_cast<int16_t>(key);
  event.value = std::clamp(velocity, 0.0f, 1.0f);
  event.note = phNextNote();
  _notes[static_cast<size_t>(channel * 128 + key)] = event.note;
  to->add(event);
}

void PhAudioPluginPlayed::end(PhAudioEventList *to, int offset, int channel,
                              int key) {
  if (!to || channel < 0 || channel > 15 || key < 0 || key > 127)
    return;
  uint32_t &note = _notes[static_cast<size_t>(channel * 128 + key)];
  if (note == 0)
    return;
  PhAudioEvent event;
  event.offset = offset;
  event.type = PhAudioEventType::NoteOff;
  event.channel = static_cast<int16_t>(channel + 1);
  event.number = static_cast<int16_t>(key);
  event.note = note;
  note = 0;
  to->add(event);
}

void PhAudioPluginPlayed::midi(PhAudioEventList *to, int offset,
                               const uint8_t (&bytes)[3]) {
  const int channel = bytes[0] & 0x0f;
  const int first = bytes[1] & 0x7f;
  const int second = bytes[2] & 0x7f;
  PhAudioEvent event;
  event.offset = offset;
  event.channel = static_cast<int16_t>(channel + 1);
  event.number = static_cast<int16_t>(first);
  switch (bytes[0] & 0xf0) {
  case 0x90:
    if (second > 0) {
      begin(to, offset, channel, first, static_cast<float>(second) / 127.0f);
      return;
    }
    [[fallthrough]];
  case 0x80:
    end(to, offset, channel, first);
    return;
  case 0xb0:
    event.type = PhAudioEventType::Control;
    event.value = static_cast<float>(second) / 127.0f;
    break;
  case 0xc0:
    event.type = PhAudioEventType::Program;
    break;
  case 0xd0:
    event.type = PhAudioEventType::Pressure;
    event.value = static_cast<float>(first) / 127.0f;
    break;
  case 0xe0:
    event.type = PhAudioEventType::PitchBend;
    event.value = std::min(
        1.0f, static_cast<float>((second << 7 | first) - 8192) / 8192.0f);
    break;
  default:
    return;
  }
  if (to)
    to->add(event);
}
