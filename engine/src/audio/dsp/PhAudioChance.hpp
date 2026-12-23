#pragma once

#include <cstdint>

// Numbers by chance, the same ones again for the same seed (splitmix64: a seed
// next to another is nothing like it). Realtime-safe.
class PhAudioChance {
private:
  uint64_t _state = 0;

public:
  PhAudioChance() = default;
  // Which of many that share a seed: a channel, a voice.
  explicit PhAudioChance(uint64_t seed, uint64_t channel = 0,
                         uint64_t voice = 0)
      : _state((seed << 32) ^ (voice << 16) ^ channel) {
    _state = next(); // two that began side by side go their own ways
  }

  uint64_t next() {
    _state += 0x9e3779b97f4a7c15ull;
    uint64_t mixed = _state;
    mixed = (mixed ^ (mixed >> 30)) * 0xbf58476d1ce4e5b9ull;
    mixed = (mixed ^ (mixed >> 27)) * 0x94d049bb133111ebull;
    return mixed ^ (mixed >> 31);
  }
  // From 0 up to 1, which it never is.
  double part() { return static_cast<double>(next() >> 11) * 0x1p-53; }
  // From -1 to 1.
  double around() { return part() * 2.0 - 1.0; }
  // One of so many, from 0 on.
  int of(int count) { return count > 0 ? static_cast<int>(part() * count) : 0; }
};
