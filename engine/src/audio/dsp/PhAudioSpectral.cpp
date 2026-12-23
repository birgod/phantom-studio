#include "audio/dsp/PhAudioSpectral.hpp"

#include "audio/dsp/PhAudioOverlap.hpp"

#include <algorithm>
#include <utility>
#include <vector>

struct PhAudioSpectralProcessor::Impl {
  std::unique_ptr<PhAudioChain> chain;
  int size = 2048;
  int overlap = 4;
  PhAudioOverlap spectra;
  // The pins of the chain, over the planes: twice as wide as those outside.
  std::vector<PhAudioPort> inputs;
  std::vector<PhAudioPort> outputs;
  std::vector<const float *> heard;
  // The planes of an output of an odd width have one more than it gives.
  std::vector<float *> given;
};

PhAudioProcessSetup
PhAudioSpectralProcessor::insideOf(const PhAudioProcessSetup &setup, int size,
                                   int overlap) {
  PhAudioProcessSetup inside = setup;
  inside.blockSize = size / 2 + 1;
  inside.spectrumSize = size;
  inside.spectrumHop = size / std::max(2, overlap);
  return inside;
}

PhAudioSpectralProcessor::PhAudioSpectralProcessor(
    std::unique_ptr<PhAudioChain> chain, int size, int overlap)
    : _impl(std::make_unique<Impl>()) {
  _impl->chain = std::move(chain);
  _impl->size = size;
  _impl->overlap = overlap;
}

PhAudioSpectralProcessor::~PhAudioSpectralProcessor() = default;

void PhAudioSpectralProcessor::prepare(const PhAudioProcessSetup &setup) {
  Impl &s = *_impl;
  s.chain->prepare(insideOf(setup, s.size, s.overlap));
  const PhAudioChain::Edge &edge = s.chain->edge();
  s.inputs.clear();
  s.outputs.clear();
  int channels = 0;
  for (const int buffer : edge.inputs) {
    const int width = s.chain->bufferChannels(buffer);
    s.inputs.push_back({channels, width, true});
    channels += width;
  }
  s.heard.assign(static_cast<size_t>(channels / 2), nullptr);
  channels = 0;
  for (const int buffer : edge.outputs) {
    const int width = s.chain->bufferChannels(buffer);
    s.outputs.push_back({channels, width, true});
    channels += (width + 1) / 2 * 2;
  }
  s.given.assign(static_cast<size_t>(channels / 2), nullptr);
  s.spectra.prepare(s.size, s.overlap, static_cast<int>(s.heard.size()),
                    static_cast<int>(s.given.size()));
}

void PhAudioSpectralProcessor::reset() { _impl->spectra.reset(); }

void PhAudioSpectralProcessor::takeOver(PhAudioProcessor &previous) {
  auto *from = dynamic_cast<PhAudioSpectralProcessor *>(&previous);
  if (!from || from->_impl->size != _impl->size ||
      from->_impl->overlap != _impl->overlap)
    return;
  _impl->chain->takeOver(*from->_impl->chain);
  _impl->spectra.takeOver(from->_impl->spectra);
}

void PhAudioSpectralProcessor::process(const PhAudioProcessBlock &block) {
  Impl &s = *_impl;
  for (int c = 0; c < block.outputChannels; ++c)
    std::fill_n(block.output[c], block.frames, 0.0f);
  if (static_cast<int>(s.given.size()) != block.outputChannels)
    return;
  for (size_t c = 0; c < s.heard.size(); ++c)
    s.heard[c] =
        static_cast<int>(c) < block.inputChannels ? block.input[c] : nullptr;
  std::copy_n(block.output, s.given.size(), s.given.data());
  for (size_t p = 0; p < s.inputs.size(); ++p)
    s.inputs[p].connected = block.inputPort(static_cast<int>(p)).connected;

  s.spectra.process(s.heard.data(), s.given.data(), block.frames,
                    [&](const float *const *in, float *const *out) {
                      PhAudioProcessBlock own;
                      own.input = in;
                      own.inputChannels = static_cast<int>(s.heard.size()) * 2;
                      own.output = out;
                      own.outputChannels = static_cast<int>(s.given.size()) * 2;
                      own.frames = s.spectra.bins();
                      own.inputPorts = s.inputs.data();
                      own.inputPortCount = static_cast<int>(s.inputs.size());
                      own.outputPorts = s.outputs.data();
                      own.outputPortCount = static_cast<int>(s.outputs.size());
                      own.transport = block.transport;
                      s.chain->processBlock(own);
                    });
}
