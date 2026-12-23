#pragma once

#include "audio/dsp/PhAudioProcessor.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

enum class PhAudioLooperCommand : uint8_t {
  Record, // the one pedal: records, plays what was, records over it, plays
  Play,
  Stop,
  Undo,
  Redo,
  Clear,
};

enum class PhAudioLooperState : uint8_t {
  Empty,
  Waiting, // for the clock, to begin
  Recording,
  Playing,
  Overdubbing,
  Stopped,
};

// What a looper is told and what it says, between a graph and the audio thread.
// One tells it; any number of loopers do it, each once.
class PH_API PhAudioLooperLink {
private:
  static constexpr uint64_t kHeld = 64;
  std::array<std::atomic<uint8_t>, kHeld> _commands{};
  std::atomic<uint64_t> _told{0};
  std::atomic<const void *> _speaker{nullptr};

public:
  std::atomic<PhAudioLooperState> state{PhAudioLooperState::Empty};
  std::atomic<double> length{0.0}; // seconds
  std::atomic<int> undos{0};
  std::atomic<int> redos{0};
  std::atomic<uint64_t> passes{0}; // how often the loop has begun

  void tell(PhAudioLooperCommand command);
  uint64_t told() const { return _told.load(std::memory_order_acquire); }
  // The next one after `seen`, which goes on by one. Not past told().
  PhAudioLooperCommand next(uint64_t &seen) const;
  // A patch to two buses has two loopers. The one that was there first says
  // how it is, until it is gone.
  bool speaks(const void *looper);
  void isGone(const void *looper);
};

/**
 * @brief Records a loop and plays it while more is recorded on top
 *
 * Inputs: the sound, and a pedal: each time that rises above 0 is a Record at
 * that very sample. Outputs: the sound, and how far the loop is, 0 to 1.
 *
 * All of it is on the audio thread and none of it waits: the memory is there
 * from the start, and what is recorded over is copied to the next take as it
 * goes, a little ahead, so that taking a layer back is no more than playing the
 * take before.
 *
 * Whatever is recorded comes up and goes down again within a few milliseconds,
 * and what goes on past the end of the loop goes on at its beginning: that is
 * all there is to a seam that is not heard.
 */
class PH_API PhAudioLooper : public PhAudioProcessor {
public:
  enum class Wait { No, Beat, Bar };
  // Its numbers, in this order.
  enum Setting : size_t {
    Quantize, // a Wait
    Bars,     // ends by itself after so many, 0 not before it is told
    Keep,     // of what is there, each time it is recorded over
    Through,  // what comes in is heard too
    Later,    // seconds by which it comes in after it was played
    SettingCount,
  };
  static constexpr double kMostLater = 0.5;

  // `longest` in seconds.
  PhAudioLooper(std::shared_ptr<PhAudioLooperLink> link, double longest,
                int undos);
  ~PhAudioLooper() override;

  void prepare(const PhAudioProcessSetup &setup) override;
  void process(const PhAudioProcessBlock &block) override;
  void reset() override;
  void takeOver(PhAudioProcessor &previous) override;

private:
  struct Tape;
  std::shared_ptr<PhAudioLooperLink> _link;
  double _longest;
  int _undos;
  std::unique_ptr<Tape> _tape;
};
