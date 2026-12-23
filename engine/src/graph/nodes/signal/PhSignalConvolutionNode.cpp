#include "graph/nodes/signal/PhSignalConvolutionNode.hpp"

#include "audio/PhAudioClip.hpp"
#include "audio/dsp/PhAudioConvolver.hpp"
#include "audio/dsp/PhAudioMath.hpp"
#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/audio/PhAudioClipResource.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <format>
#include <vector>

namespace {

using Kernel = PhAudioConvolver::Kernel;

class ConvolutionProcessor : public PhAudioProcessor {
private:
  std::shared_ptr<const Kernel> _kernel;
  PhAudioConvolver _convolver;
  std::vector<float> _wet;
  std::vector<PhAudioGlide> _mixes; // one a channel, all alike
  std::vector<PhAudioGlide> _levels;

public:
  explicit ConvolutionProcessor(std::shared_ptr<const Kernel> kernel)
      : _kernel(std::move(kernel)) {}

  void prepare(const PhAudioProcessSetup &setup) override {
    const int channels = std::max(0, setup.outputChannels);
    _convolver.prepare(_kernel, channels);
    _wet.assign(static_cast<size_t>(std::max(1, setup.blockSize)), 0.0f);
    _mixes.assign(static_cast<size_t>(channels), {});
    _levels.assign(static_cast<size_t>(channels), {});
    for (auto *glides : {&_mixes, &_levels})
      for (PhAudioGlide &glide : *glides)
        glide.prepare(0.01, std::max(1, setup.sampleRate));
  }
  void reset() override { _convolver.reset(); }
  void takeOver(PhAudioProcessor &previous) override {
    auto *from = dynamic_cast<ConvolutionProcessor *>(&previous);
    if (!from || from->_mixes.size() != _mixes.size())
      return;
    _convolver.takeOver(from->_convolver);
    for (size_t i = 0; i < _mixes.size(); ++i) {
      _mixes[i].takeOver(from->_mixes[i]);
      _levels[i].takeOver(from->_levels[i]);
    }
  }

  void process(const PhAudioProcessBlock &block) override {
    const int channels =
        std::min(block.outputChannels, static_cast<int>(_mixes.size()));
    const int frames = std::min(block.frames, static_cast<int>(_wet.size()));
    for (int c = 0; c < channels; ++c) {
      const float *in = phPinChannel(block, block.inputPort(0), c);
      float *out = block.output[c];
      // With no recording it is as if it were not there.
      if (!_kernel) {
        if (in)
          std::copy_n(in, frames, out);
        else
          std::fill_n(out, frames, 0.0f);
        continue;
      }
      _convolver.process(c, in, _wet.data(), frames);
      PhAudioGlide &mix = _mixes[static_cast<size_t>(c)];
      PhAudioGlide &level = _levels[static_cast<size_t>(c)];
      mix.setTarget(phParameter(block, 0));
      level.setTarget(phDecibelsToGain(phParameter(block, 1)));
      for (int f = 0; f < frames; ++f) {
        const auto wet = static_cast<float>(mix.next());
        const float dry = in ? in[f] : 0.0f;
        out[f] = dry * (1.0f - wet) + _wet[static_cast<size_t>(f)] * wet *
                                          static_cast<float>(level.next());
      }
    }
  }
};

// The recording at the rate the patch runs at, and no longer than it can be.
std::vector<float> samplesAt(const PhAudioClip &clip, int sampleRate) {
  const std::vector<float> &from = *clip.samples();
  const auto channels = static_cast<size_t>(clip.channels());
  const auto there = static_cast<size_t>(clip.frameCount());
  const double step = static_cast<double>(clip.sampleRate()) / sampleRate;
  const auto frames = static_cast<size_t>(
      std::min(std::floor(static_cast<double>(there) / step),
               PhAudioConvolver::kLongest * sampleRate));
  std::vector<float> samples(std::max<size_t>(1, frames) * channels);
  for (size_t f = 0; f * channels < samples.size(); ++f) {
    const double at = static_cast<double>(f) * step;
    const auto whole = static_cast<size_t>(at);
    const auto part = static_cast<float>(at - static_cast<double>(whole));
    for (size_t c = 0; c < channels; ++c) {
      const auto sample = [&](size_t frame) {
        return frame < there ? from[frame * channels + c] : 0.0f;
      };
      samples[f * channels + c] =
          std::lerp(sample(whole), sample(whole + 1), part);
    }
  }
  return samples;
}

} // namespace

struct PhSignalConvolutionNode::Impl {
  PhRef<PhAudioClipResource> impulse;
  bool normalize = true;

  // Making it ready takes a while, and a chain is built anew at every edit.
  mutable std::shared_ptr<const Kernel> kernel;
  mutable std::shared_ptr<const std::vector<float>> of;
  mutable int sampleRate = 0;
  mutable bool normalized = false;

  std::shared_ptr<const PhAudioClip> clip() const {
    const auto *resource = impulse.get();
    auto held = resource ? resource->clip() : nullptr;
    return held && held->isValid() ? held : nullptr;
  }

  std::shared_ptr<const Kernel> ready(int rate) const {
    const auto held = clip();
    if (!held) {
      kernel.reset();
      of.reset();
      return nullptr;
    }
    if (kernel && of == held->samples() && sampleRate == rate &&
        normalized == normalize)
      return kernel;
    std::vector<float> samples = samplesAt(*held, rate);
    if (normalize) {
      // Noise comes out as loud as it goes in, of the louder channel.
      const auto channels = static_cast<size_t>(held->channels());
      double most = 0.0;
      for (size_t c = 0; c < channels; ++c) {
        double power = 0.0;
        for (size_t i = c; i < samples.size(); i += channels)
          power += static_cast<double>(samples[i]) * samples[i];
        most = std::max(most, power);
      }
      if (most > 0.0 && std::isfinite(most))
        for (float &sample : samples)
          sample = static_cast<float>(sample / std::sqrt(most));
    }
    kernel = PhAudioConvolver::make(samples, held->channels());
    of = held->samples();
    sampleRate = rate;
    normalized = normalize;
    return kernel;
  }
};

PhSignalConvolutionNode::PhSignalConvolutionNode()
    : PhSignalSettingsNode("Convolution", {0.3f, 0.0f}),
      _impl(std::make_unique<Impl>()) {
  addSignalInput("in");
  addSignalOutput("out");
}

PhSignalConvolutionNode::~PhSignalConvolutionNode() = default;

PhRef<PhAudioClipResource> PhSignalConvolutionNode::impulse() const {
  return _impl->impulse.shared();
}
void PhSignalConvolutionNode::setImpulse(PhRef<PhAudioClipResource> impulse) {
  if (_impl->impulse.shared() == impulse.shared())
    return;
  _impl->impulse = impulse.shared();
  notifyPropertyChanged("impulse");
}

bool PhSignalConvolutionNode::normalize() const { return _impl->normalize; }
void PhSignalConvolutionNode::setNormalize(bool normalize) {
  if (_impl->normalize == normalize)
    return;
  _impl->normalize = normalize;
  notifyPropertyChanged("normalize");
}

PhDiagnostic PhSignalConvolutionNode::status() const {
  const auto clip = _impl->clip();
  if (!clip)
    return PhDiagnostic::info("With no recording, the sound goes by as it is.");
  if (clip->duration() > PhAudioConvolver::kLongest)
    return PhDiagnostic::warning(
        std::format("Of the recording, only the first {:.0f} seconds count.",
                    PhAudioConvolver::kLongest));
  return PhDiagnostic::ok("");
}

int PhSignalConvolutionNode::outputPortChannels(int,
                                                std::span<const int> inputs,
                                                int) const {
  const auto clip = _impl->clip();
  return std::max(inputs.empty() ? 1 : inputs.front(),
                  clip ? clip->channels() : 1);
}

// The samples it reads: a clip that was loaded since, or again, is another.
uint64_t PhSignalConvolutionNode::processorSignature() const {
  const auto clip = _impl->clip();
  return (clip ? std::bit_cast<uintptr_t>(clip->samples().get()) : 0) * 2 +
         (_impl->normalize ? 1 : 0);
}

std::unique_ptr<PhAudioProcessor> PhSignalConvolutionNode::createProcessor(
    const PhAudioProcessSetup &setup) const {
  return std::make_unique<ConvolutionProcessor>(
      _impl->ready(std::max(1, setup.sampleRate)));
}

PH_REGISTRATION {
  PhType<PhSignalConvolutionNode>("SignalConvolutionNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "A sound as it would be where a recording was made: an impulse "
                "response, of a clap in a hall or a click through a "
                "loudspeaker. Not a frame late.")
      .property("impulse", &PhSignalConvolutionNode::impulse,
                &PhSignalConvolutionNode::setImpulse)
      .meta(PhMeta::Description,
            "The recording, up to 30 seconds of it. One of two channels makes "
            "a sound of one wide.")
      .property("mix", &PhSignalConvolutionNode::mix,
                &PhSignalConvolutionNode::setMix)
      .meta(PhMeta::Description,
            "0 is the sound as it was, and 1 only what the place makes of it.")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .property("level", &PhSignalConvolutionNode::level,
                &PhSignalConvolutionNode::setLevel)
      .meta(PhMeta::Description, "How loud what the place makes of it is.")
      .meta(PhMeta::Unit, "dB")
      .meta(PhMeta::Min, -60.0)
      .meta(PhMeta::Max, 24.0)
      .meta(PhMeta::Step, 0.5)
      .property("normalize", &PhSignalConvolutionNode::normalize,
                &PhSignalConvolutionNode::setNormalize)
      .meta(PhMeta::Description,
            "Whether every recording is taken to be as loud as the others, "
            "rather than as it was recorded.")
      .readOnlyProperty("status", &PhSignalConvolutionNode::status);
}
