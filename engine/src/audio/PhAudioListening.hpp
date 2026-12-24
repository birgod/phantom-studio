#pragma once

#include "audio/dsp/PhAudioProcessor.hpp"
#include "reflection/PhVariant.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

/**
 * @brief The sound a node of the graph looks into, whichever way it comes
 *
 * There are two: the `audio` of a microphone or a video, a block at a time on a
 * wire, and the `signal` of a patch, which the audio thread puts on a tape that
 * is read here once a frame. The node asks for what is new in its process(),
 * and has the last of it, some seconds long, to work on.
 */
class PhAudioListening {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  explicit PhAudioListening(double longest); // seconds
  ~PhAudioListening();

  // As the graph starts, and in its onUpdate().
  void start();
  void pass(double deltaTime);
  // True when there is something new: more sound, or, once there has been none
  // for a while, silence.
  bool listen(const PhVariant &audio, bool toSignal);

  // Interleaved; empty when it is quiet. The last fresh() frames are new since
  // the time before.
  const std::vector<float> &heard() const;
  size_t fresh() const;
  int channels() const;
  int sampleRate() const;
  // When the end of it is heard, on the mix clock in frames. Only of a signal:
  // a block on a wire does not say.
  std::optional<int64_t> endFrame() const;
  // The last `frames` of it as one channel; fewer when there are not so many.
  std::vector<float> mono(size_t frames) const;

  // For the node's own createProcessor(), of a signal input.
  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const;
};
