#pragma once

#include "audio/dsp/PhAudioChain.hpp"
#include "audio/dsp/PhAudioProcessor.hpp"
#include "reflection/PhApi.hpp"

#include <atomic>
#include <cstddef>
#include <memory>
#include <vector>

// Whose voice a new note is given when every one of them is held.
enum class PhVoiceStealing {
  Oldest,   // the note that was played first
  Quietest, // the one that is missed least
  None,     // nobody's: the new note is not heard
};

// The numbers a PhAudioVoicesProcessor reads.
enum : size_t {
  PhVoicesParamStealing = 0, // a PhVoiceStealing
  PhVoicesParamPedal = 1,    // whether the pedals do what a piano's do
  PhVoicesParamTail = 2,     // seconds of silence a voice may have in it
  PhVoicesParamCount = 3,
};

/**
 * @brief The same chain many times over, one note to each
 *
 * What makes a chord of what plays one note. Every event pin's notes are dealt
 * out: a note goes to a voice that rests, else to the quietest that is only
 * fading, else to one that is taken from another note. What moves a whole
 * channel -- a knob, the pitch wheel -- goes to the voices whose note is on it,
 * and a voice that is given a note is told how they stand. The pedals of a
 * piano work as on one: controller 64 holds every note, 66 those that are on as
 * it goes down, and 67 makes those that begin softer.
 *
 * A voice whose note has ended runs until it has been silent for a while, and
 * then costs nothing. With no event pin there is nobody to deal to, and all of
 * them run.
 *
 * Its pins are the edges of the chains (PhAudioChain::setEdge). What they give
 * is summed; or, apart, side by side at each output, the first voice's channels
 * first.
 */
class PH_API PhAudioVoicesProcessor : public PhAudioProcessor {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  // `playing` is told how many run, after each block; it may be null.
  // `latency` is by how many frames what a voice gives is late: so much longer
  // it is waited for.
  PhAudioVoicesProcessor(std::vector<std::unique_ptr<PhAudioChain>> voices,
                         bool apart,
                         std::shared_ptr<std::atomic<int>> playing = nullptr,
                         int latency = 0);
  ~PhAudioVoicesProcessor() override;

  PhAudioVoicesProcessor(const PhAudioVoicesProcessor &) = delete;
  PhAudioVoicesProcessor &operator=(const PhAudioVoicesProcessor &) = delete;

  void prepare(const PhAudioProcessSetup &setup) override;
  void process(const PhAudioProcessBlock &block) override;
  void takeOver(PhAudioProcessor &previous) override;
};
