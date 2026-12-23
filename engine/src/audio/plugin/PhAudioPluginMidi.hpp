#pragma once

#include "audio/dsp/PhAudioEvents.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <cstdint>

// An event as MIDI has it: how many bytes, 0 for one it has no word for.
// Silence is for every channel by itself: `channel` counts from 1.
PH_API int phMidiOfEvent(const PhAudioEvent &event, uint8_t (&bytes)[3]);

/**
 * @brief What a plugin plays, on its way out as events
 *
 * A plugin says which key begins and which ends; an event says which note.
 * Realtime-safe.
 */
class PH_API PhAudioPluginPlayed {
private:
  std::array<uint32_t, 16 * 128> _notes{}; // by channel and key; 0 is none

public:
  // Channels count from 0. `to` may be null.
  void begin(PhAudioEventList *to, int offset, int channel, int key,
             float velocity);
  void end(PhAudioEventList *to, int offset, int channel, int key);
  void midi(PhAudioEventList *to, int offset, const uint8_t (&bytes)[3]);
};
