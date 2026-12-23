#pragma once

#include "audio/dsp/PhAudioProcessor.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

/**
 * @brief Sound held back by a number of frames
 *
 * What makes the one path through a patch as late as another that has something
 * slow on it, so that both are heard as one.
 */
class PH_API PhAudioWait {
private:
  std::vector<std::vector<float>> _held; // by channel, going round
  size_t _at = 0;                        // the oldest there is
  size_t _frames = 0;

public:
  void prepare(int frames, int channels);
  void reset();
  // Goes on from where one of the same shape was.
  void takeOver(PhAudioWait &previous);

  int frames() const { return static_cast<int>(_frames); }

  // Realtime-safe. `input` may have nulls in it, which are silent; both sides
  // may be the same memory. As many channels as it was prepared for.
  void process(const float *const *input, float *const *output, int frames);
};

/**
 * @brief The same for what is played
 *
 * Of a fixed size too: what there is no room for is left out, ends last.
 */
class PH_API PhAudioEventWait {
private:
  struct Held {
    PhAudioEvent event;
    int64_t due = 0;
  };
  static constexpr size_t kRoom = PhAudioEventList::kRoom * 4;

  std::vector<Held> _held; // going round
  size_t _first = 0;
  size_t _count = 0;
  int64_t _now = 0;
  int _frames = 0;

public:
  void prepare(int frames);
  void reset();
  void takeOver(PhAudioEventWait &previous);

  // Realtime-safe.
  void process(const PhAudioEventList &input, PhAudioEventList &output,
               int frames);
};

/**
 * @brief A step of a chain that does nothing but wait
 *
 * Of its first signal pin, its first event pin, or both.
 */
class PH_API PhAudioWaitProcessor : public PhAudioProcessor {
private:
  int _frames = 0;
  PhAudioWait _sound;
  PhAudioEventWait _events;

public:
  explicit PhAudioWaitProcessor(int frames) : _frames(frames) {}

  void prepare(const PhAudioProcessSetup &setup) override;
  void process(const PhAudioProcessBlock &block) override;
  void reset() override;
  void takeOver(PhAudioProcessor &previous) override;
};
