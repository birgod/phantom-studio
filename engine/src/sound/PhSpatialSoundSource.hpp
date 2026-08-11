#pragma once

#include "PhApi.hpp"
#include "PhAudioSpatializer.hpp"
#include "PhSoundSource.hpp"
#include <memory>

/**
 * @brief A sound heard from somewhere
 *
 * Wraps another source and places it in the speaker layout. It is the bridge
 * between the mixer's world -- interleaved, device-width, pull -- and the
 * processor's -- planar, one channel in, the layout out. The conversion lives
 * here because this is where the two meet, and nowhere else has to know.
 *
 * Where it is arrives through PhAudioParameters, so a source that moves every
 * frame costs a handful of numbers rather than anything being rebuilt. Nothing
 * about the scene reaches the audio thread: the component works out the
 * direction and the distance, and only those are published.
 */
class PH_API PhSpatialSoundSource : public PhSoundSource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  // `inner` is pulled for one channel and stays owned by the caller, which
  // must outlive this.
  PhSpatialSoundSource(PhSoundSource *inner, int sampleRate, int channels);
  ~PhSpatialSoundSource() override;

  PhSpatialSoundSource(const PhSpatialSoundSource &) = delete;
  PhSpatialSoundSource &operator=(const PhSpatialSoundSource &) = delete;

  // Control thread. Azimuth and elevation in radians, distance in metres.
  void setPosition(float azimuth, float elevation, float distance, float gain);

  // Speakers to render into. Follows the device unless a rig says otherwise.
  void setLayout(const PhAudioSpeakerLayout &layout);

  int read(float *out, int frames, int channels) override;
  bool isFinished() const override;
};
