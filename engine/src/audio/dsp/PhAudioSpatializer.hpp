#pragma once

#include "audio/dsp/PhAudioProcessor.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>
#include <vector>

/**
 * @brief Where the speakers are
 *
 * Angles around the listener, in radians, measured clockwise from straight
 * ahead. One entry per output channel.
 *
 * Derived from the channel count when nobody says otherwise, which is a guess
 * -- but a guess a person can correct, and better than pretending a 16-channel
 * device is stereo.
 */
struct PhAudioSpeakerLayout {
  std::vector<float> azimuths;

  int channels() const { return static_cast<int>(azimuths.size()); }
};

// The usual arrangement for a channel count: mono is straight ahead, stereo is
// the conventional pair, and anything else is an even ring. A dome or a real
// rig replaces this with its own measurements.
PH_API PhAudioSpeakerLayout phDefaultSpeakerLayout(int channels);

/**
 * @brief Places one source in the listener's world
 *
 * Per source, not per scene. Panning, ambisonic encoding and HRTF are all
 * linear in the source signal, so each source can be rendered on its own and
 * the results simply added -- which is what the chain's summing buses already
 * do. That is why this produces a processor rather than owning a mix.
 *
 * What is genuinely not per-source -- reflections, occlusion, a room -- needs
 * scene geometry and a shared simulation, and belongs to a backend that can
 * be handed the scene, not to this.
 */
class PH_API PhAudioSpatializer {
public:
  virtual ~PhAudioSpatializer() = default;

  virtual std::string name() const = 0;
  virtual std::string displayName() const { return name(); }

  // A processor rendering one source into `layout`. Position and distance
  // arrive as parameters, so a source that moves does not rebuild anything.
  virtual std::unique_ptr<PhAudioProcessor>
  createSourceProcessor(const PhAudioSpeakerLayout &layout) = 0;
};

// Parameter layout every spatialiser source processor reads. Fixed here rather
// than per backend so the node that writes them does not have to know which
// one is installed.
enum : size_t {
  PhSpatialParamAzimuth = 0,   // radians, clockwise from ahead
  PhSpatialParamElevation = 1, // radians, up from the horizon
  PhSpatialParamDistance = 2,  // metres
  PhSpatialParamGain = 3,
  PhSpatialParamCount = 4,
};

/**
 * @brief The builtin: distance attenuation and amplitude panning
 *
 * No head, no room, no ears -- what it knows is where the speakers are and
 * where the sound is. That covers the case this engine is actually pointed at,
 * a rig of real speakers in a real space, which is the one thing a binaural
 * renderer cannot do.
 */
PH_API std::unique_ptr<PhAudioSpatializer> phCreatePanningSpatializer();

/**
 * @brief For two ears with nothing between them and the sound
 *
 * What a head and its ears do to a sound that comes from somewhere, on the
 * first two channels whatever the layout is: also above, below and behind. For
 * headphones only -- over speakers the listener's own head does it again.
 */
PH_API std::unique_ptr<PhAudioSpatializer> phCreateHeadphoneSpatializer();
