#include "audio/device/PhSpatialAudioSource.hpp"

#include "audio/dsp/PhAudioParameters.hpp"

#include <algorithm>
#include <vector>

namespace {

// A second of headroom: no device asks for more in one callback, and sizing
// once is what keeps read() free of allocation.
constexpr double kScratchSeconds = 1.0;

} // namespace

struct PhSpatialAudioSource::Impl {
  PhAudioSource *inner = nullptr;
  int sampleRate = 48000;
  int channels = 2;

  bool headphones = false;
  std::unique_ptr<PhAudioSpatializer> spatializer;
  std::unique_ptr<PhAudioProcessor> processor;
  PhAudioSpeakerLayout layout;

  PhAudioParameters parameters{PhSpatialParamCount};
  std::vector<float> parameterValues =
      std::vector<float>(PhSpatialParamCount, 0.0f);

  // Planar staging. One channel in because a placed sound is a sound, not an
  // image; `channels` out because that is what the speakers are.
  std::vector<float> mono;
  std::vector<float> planarOut;
  std::vector<const float *> inPlanes;
  std::vector<float *> outPlanes;

  int blockFrames = 0;

  void rebuild() {
    if (!spatializer)
      spatializer = headphones ? phCreateHeadphoneSpatializer()
                               : phCreatePanningSpatializer();
    processor = spatializer->createSourceProcessor(layout);

    blockFrames = static_cast<int>(kScratchSeconds * sampleRate);
    mono.assign(static_cast<size_t>(blockFrames), 0.0f);
    planarOut.assign(static_cast<size_t>(blockFrames) * channels, 0.0f);

    inPlanes = {mono.data()};
    outPlanes.resize(static_cast<size_t>(channels));
    for (int c = 0; c < channels; ++c)
      outPlanes[c] = planarOut.data() + static_cast<size_t>(c) * blockFrames;

    PhAudioProcessSetup setup;
    setup.sampleRate = sampleRate;
    setup.blockSize = blockFrames;
    setup.inputChannels = 1;
    setup.outputChannels = channels;
    processor->prepare(setup);
  }
};

PhSpatialAudioSource::PhSpatialAudioSource(PhAudioSource *inner, int sampleRate,
                                           int channels, bool headphones)
    : _impl(std::make_unique<Impl>()) {
  _impl->inner = inner;
  _impl->sampleRate = std::max(1, sampleRate);
  _impl->channels = std::max(1, channels);
  _impl->headphones = headphones;
  _impl->layout = phDefaultSpeakerLayout(_impl->channels);
  _impl->rebuild();

  // A source with nowhere published yet is straight ahead at arm's length,
  // not silent: an unset position should sound like a mistake in placement,
  // not like a broken player.
  setPosition(0.0f, 0.0f, 1.0f, 1.0f);
}

PhSpatialAudioSource::~PhSpatialAudioSource() = default;

void PhSpatialAudioSource::setPosition(float azimuth, float elevation,
                                       float distance, float gain) {
  float values[PhSpatialParamCount];
  values[PhSpatialParamAzimuth] = azimuth;
  values[PhSpatialParamElevation] = elevation;
  values[PhSpatialParamDistance] = distance;
  values[PhSpatialParamGain] = gain;
  _impl->parameters.publish(values, PhSpatialParamCount);
}

void PhSpatialAudioSource::setLayout(const PhAudioSpeakerLayout &layout) {
  _impl->layout = layout;
  _impl->rebuild();
}

bool PhSpatialAudioSource::isFinished() const {
  return _impl->inner && _impl->inner->isFinished();
}

int PhSpatialAudioSource::read(float *out, int frames, int channels) {
  if (!out || !_impl->inner || frames <= 0)
    return 0;
  frames = std::min(frames, _impl->blockFrames);

  // One channel out of the inner source: whatever it would have made of a
  // stereo request, a sound that is somewhere has only one signal.
  std::fill_n(_impl->mono.begin(), frames, 0.0f);
  const int produced = _impl->inner->read(_impl->mono.data(), frames, 1);
  if (produced <= 0)
    return 0;

  _impl->parameters.read(_impl->parameterValues.data(),
                         _impl->parameterValues.size());

  PhAudioProcessBlock block;
  block.input = _impl->inPlanes.data();
  block.output = _impl->outPlanes.data();
  block.inputChannels = 1;
  block.outputChannels = _impl->channels;
  block.frames = produced;
  block.params = _impl->parameterValues.data();
  block.paramCount = static_cast<int>(_impl->parameterValues.size());
  _impl->processor->process(block);

  const int shared = std::min(channels, _impl->channels);
  for (int f = 0; f < produced; ++f) {
    for (int c = 0; c < shared; ++c)
      out[f * channels + c] = _impl->outPlanes[c][f];
    for (int c = shared; c < channels; ++c)
      out[f * channels + c] = 0.0f;
  }
  return produced;
}
