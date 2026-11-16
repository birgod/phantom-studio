#pragma once

#include "reflection/PhApi.hpp"

#include <cstddef>
#include <memory>
#include <vector>

// Says, a frame at a time, how likely it is that someone is speaking. One per
// stream: a detector remembers what it has heard (a noise floor, a network's
// state), so two streams do not share one.
//
// The engine has an energy detector (phCreateEnergyVoiceDetector); a plugin
// may bring a better one through a voice detector node (PhVoiceDetectorNode --
// Silero, in PhantomWhisper). Splitting speech into utterances is
// PhSpeechSegmenter's.
class PH_API PhVoiceDetector {
public:
  virtual ~PhVoiceDetector() = default;

  virtual int sampleRate() const = 0;   // mono, the rate it listens at
  virtual size_t frameSize() const = 0; // samples per decision
  // One probability (0..1) per whole frame in `samples`; `frames` of them.
  // Several at once, since some detectors pay for each call.
  virtual void process(const float *samples, size_t frames,
                       std::vector<float> &probabilities) = 0;
  // Forget what was heard: a new stream.
  virtual void reset() = 0;
};

// Speech as loudness above the room: the level of each 20 ms frame against a
// noise floor that follows the room when it is quiet. Cheap and needs no
// model, but a door slam is speech to it; a neural detector is not fooled.
PH_API std::unique_ptr<PhVoiceDetector> phCreateEnergyVoiceDetector();
