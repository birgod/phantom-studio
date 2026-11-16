#pragma once

#include "reflection/PhApi.hpp"

#include <memory>
#include <vector>

// CPU-side decoded audio: an immutable, interleaved float PCM buffer tagged
// with channel count and sample rate. GPU/device-free, so it can be decoded,
// analyzed and passed between graph nodes / plugins as shared_ptr<const
// PhAudioClip>. PhAudioClipResource gives it asset identity; playback lives in
// PhAudioPlayer (scene side), mirroring the PhImage / PhImageTextureResource
// and PhMesh3d / PhMesh3dResource data/resource split.
//
// The PCM is held as shared_ptr<const vector<float>> so a clip can be shared to
// a realtime voice without copying and outlive edits to its owning resource.
class PH_API PhAudioClip {
private:
  std::shared_ptr<const std::vector<float>> _samples;
  int _channels = 0;
  int _sampleRate = 0;

public:
  PhAudioClip() = default;
  PhAudioClip(std::shared_ptr<const std::vector<float>> samples, int channels,
              int sampleRate);

  void clear();
  bool isValid() const;

  // Interleaved float samples (channels frames). Never null after a valid set;
  // may be null on a default-constructed clip.
  const std::shared_ptr<const std::vector<float>> &samples() const {
    return _samples;
  }
  int channels() const { return _channels; }
  int sampleRate() const { return _sampleRate; }

  // Number of sample frames (samples / channels).
  int frameCount() const;
  double duration() const;
};
