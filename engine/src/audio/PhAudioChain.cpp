#include "PhAudioChain.hpp"
#include <algorithm>
#include <vector>

struct PhAudioChain::Impl {
  std::vector<std::unique_ptr<PhAudioProcessor>> processors;
  PhAudioProcessSetup setup;

  // Two planar buffer sets, ping-ponged between processors. Distinct rather
  // than in place because the process() contract names input and output
  // separately, and a processor that reads while writing the same memory is a
  // bug that only shows on some inputs.
  std::vector<float> storage[2];
  std::vector<float *> planes[2];

  void resize() {
    const size_t channels = static_cast<size_t>(std::max(0, setup.channels));
    const size_t frames = static_cast<size_t>(std::max(0, setup.blockSize));
    for (int b = 0; b < 2; ++b) {
      storage[b].assign(channels * frames, 0.0f);
      planes[b].resize(channels);
      for (size_t c = 0; c < channels; ++c)
        planes[b][c] = storage[b].data() + c * frames;
    }
  }
};

PhAudioChain::PhAudioChain() : _impl(std::make_unique<Impl>()) {}

PhAudioChain::~PhAudioChain() = default;

void PhAudioChain::add(std::unique_ptr<PhAudioProcessor> processor) {
  if (processor)
    _impl->processors.push_back(std::move(processor));
}

size_t PhAudioChain::size() const { return _impl->processors.size(); }

void PhAudioChain::prepare(const PhAudioProcessSetup &setup) {
  _impl->setup = setup;
  _impl->resize();
  for (auto &processor : _impl->processors)
    processor->prepare(setup);
}

const PhAudioProcessSetup &PhAudioChain::setup() const { return _impl->setup; }

void PhAudioChain::processInterleaved(float *io, int channels, int frames) {
  if (!io || frames <= 0 || _impl->processors.empty())
    return;
  // A chain prepared for a different width would write outside its buffers.
  if (channels != _impl->setup.channels || channels <= 0)
    return;

  const int blockSize = std::max(1, _impl->setup.blockSize);

  for (int offset = 0; offset < frames; offset += blockSize) {
    const int n = std::min(blockSize, frames - offset);
    float *chunk = io + static_cast<size_t>(offset) * channels;

    int src = 0;
    for (int c = 0; c < channels; ++c)
      for (int f = 0; f < n; ++f)
        _impl->planes[src][c][f] = chunk[f * channels + c];

    for (auto &processor : _impl->processors) {
      const int dst = 1 - src;
      PhAudioProcessBlock block;
      block.input = _impl->planes[src].data();
      block.output = _impl->planes[dst].data();
      block.channels = channels;
      block.frames = n;
      processor->process(block);
      src = dst;
    }

    for (int c = 0; c < channels; ++c)
      for (int f = 0; f < n; ++f)
        chunk[f * channels + c] = _impl->planes[src][c][f];
  }
}
