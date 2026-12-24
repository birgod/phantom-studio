#pragma once

#include "audio/PhAudioClip.hpp"
#include "audio/dsp/PhAudioEvents.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <bitset>
#include <cstdint>
#include <memory>
#include <vector>

// Recordings laid over keys, and what plays them by notes.

enum class PhSamplePlay : uint8_t {
  WhileHeld,     // to its end, or until the key is let go of
  ToTheEnd,      // whatever the key does: a drum
  Loop,          // round its loop, or all of it, until it has died away
  LoopWhileHeld, // and on to its end once the key is let go of
};

// One recording, and for which notes it is.
struct PhSampleZone {
  std::shared_ptr<const PhAudioClip> clip; // null or empty: silent
  int lowKey = 0;
  int highKey = 127;
  int rootKey = 60;      // the one it sounds at as it was recorded
  float keyTrack = 1.0f; // semitones to a key
  float tune = 0.0f;     // semitones
  int lowVelocity = 0;   // 0 to 127, both ends in it
  int highVelocity = 127;
  // Where in these it grows from silence and dies away again, to go over into
  // another as a note is played harder. Both ends the same: it does not.
  int fadeInFrom = 0;
  int fadeInTo = 0;
  int fadeOutFrom = 127;
  int fadeOutTo = 127;
  float velocityTrack = 1.0f; // 0: as loud however hard it is played
  float volume = 0.0f;        // dB
  float pan = 0.0f;           // -1 to 1

  PhSamplePlay play = PhSamplePlay::ToTheEnd;
  // In frames of the clip. An end of 0 is the clip's own.
  int64_t start = 0;
  int64_t end = 0;
  int64_t loopStart = 0;
  int64_t loopEnd = 0;

  // Seconds, and a part of 1. Less than 0 is what the whole sampler has.
  float attack = -1.0f;
  float hold = 0.0f; // as loud as it gets, before it decays
  float decay = -1.0f;
  float sustain = -1.0f;
  float release = -1.0f;

  int group = 0; // 0: none
  int offBy = 0; // the group that ends it as one of it begins
  // Of several that take turns, how many there are and which this is, from 1.
  int turns = 1;
  int turn = 1;
  // Where a throw of the dice has to be, 0 to 1, for it to be this one.
  float lowChance = 0.0f;
  float highChance = 1.0f;
  // The key that was the last of its kind to be pressed; -1 for any.
  int switchKey = -1;
  struct Condition {
    int control = 0;
    int low = 0; // 0 to 127, both ends in it
    int high = 127;
  };
  std::vector<Condition> conditions; // what the knobs have to be at
  struct Level {
    int control = 0;
    float depth = 1.0f;
  };
  // The knobs that say how loud it is, each this much where it is all the way
  // up and silence where it is down.
  std::vector<Level> levels;
};

struct PhSampleMap {
  std::vector<PhSampleZone> zones;
  int switchKey = -1; // until one is pressed; -1 for the lowest there is
  // What the knobs are at until they are moved, 0 to 127.
  std::array<uint8_t, 128> controls{};

  size_t bytes() const; // of the recordings, each once
};

// Plays a map: a voice for each recording a note is for. Realtime-safe once it
// is prepared.
class PH_API PhAudioSampler {
public:
  static constexpr int kMostVoices = 128;

  struct Settings {
    int voices = 32; // the oldest gives way
    float attack = 0.0f;
    float decay = 0.0f;
    float sustain = 1.0f;
    float release = 0.1f;
    float pitch = 0.0f; // semitones
    float bendRange = 2.0f;
    float velocity = 1.0f; // how much there is of velocityTrack
  };

  // Not on the audio thread.
  void prepare(std::shared_ptr<const PhSampleMap> map, int sampleRate);
  // Goes on with what `previous` plays, of another map too: that is kept until
  // it has been played.
  void takeOver(PhAudioSampler &previous);

  void play(const PhAudioEvent &event, const Settings &settings);
  // Adds nothing: `left` and `right` are written.
  void render(float *left, float *right, int frames, const Settings &settings);
  void silence();

  int playing() const;

private:
  enum class Stage : uint8_t { Off, Attack, Hold, Decay, Release };
  struct Voice {
    const PhSampleZone *zone = nullptr;
    uint8_t map = 0; // which of _maps it is of
    Stage stage = Stage::Off;
    uint32_t note = 0;
    int16_t channel = 1;
    int16_t key = 60;
    uint64_t order = 0; // of its note, among all there were
    double phase = 0.0; // frames into the clip
    float left = 1.0f;
    float right = 1.0f;
    float level = 0.0f;     // of the envelope
    int holds = 0;          // frames, before it decays
    float mixed = 1.0f;     // what the knobs make of it
    float release = 0.1f;   // seconds, once it is let go of
    bool isHeld = false;    // by its key
    bool isLatched = false; // by the pedal, its key being up
    bool loops = false;
    float lastLeft = 0.0f;
    float lastRight = 0.0f;
  };
  struct Channel {
    float bend = 0.0f;
    std::array<uint8_t, 128> controls{};
  };

  // The one that is played, and those of before that still sound. ⚠️ None is let
  // go of while there is sound: that is for whoever deletes this.
  std::array<std::shared_ptr<const PhSampleMap>, 5> _maps;
  int _sampleRate = 48000;
  std::vector<Voice> _voices;
  std::vector<uint32_t> _turns; // how often each zone's was the turn of one
  std::bitset<128> _switches;
  int _switch = -1;
  std::array<Channel, 16> _channels{};
  uint64_t _order = 0;
  uint32_t _dice = 0x9e3779b9u;
  // What is left of voices that were cut off, dying away.
  float _tailLeft = 0.0f;
  float _tailRight = 0.0f;
  float _tailFalls = 0.0f;

  void begin(const PhAudioEvent &event, const Settings &settings);
  float mixOf(const PhSampleZone &zone, int channel) const;
  void letGo(Voice &voice, float seconds);
  void cut(Voice &voice);
  Voice &room(int most);
  void run(Voice &voice, float *left, float *right, int frames,
           const Settings &settings);
};
