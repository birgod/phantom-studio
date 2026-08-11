#include "PhAudioChain.hpp"
#include <algorithm>
#include <vector>

namespace {

struct Step {
  enum class Kind { Process, Sum, Clear };
  Kind kind = Kind::Clear;
  std::unique_ptr<PhAudioProcessor> processor;
  int a = -1; // Process: input bus. Sum: source. Clear: the bus.
  int b = -1; // Process: output bus. Sum: destination.
};

} // namespace

struct PhAudioChain::Impl {
  std::vector<Step> steps;
  PhAudioProcessSetup setup;
  int buses = 0;
  int inputBus = -1;
  int outputBus = -1;

  // One planar block per bus.
  std::vector<std::vector<float>> storage;
  std::vector<std::vector<float *>> planes;

  bool validBus(int bus) const { return bus >= 0 && bus < buses; }

  void resize() {
    const size_t channels = static_cast<size_t>(std::max(0, setup.channels));
    const size_t frames = static_cast<size_t>(std::max(0, setup.blockSize));
    storage.assign(static_cast<size_t>(buses), {});
    planes.assign(static_cast<size_t>(buses), {});
    for (int b = 0; b < buses; ++b) {
      storage[b].assign(channels * frames, 0.0f);
      planes[b].resize(channels);
      for (size_t c = 0; c < channels; ++c)
        planes[b][c] = storage[b].data() + c * frames;
    }
  }
};

PhAudioChain::PhAudioChain() : _impl(std::make_unique<Impl>()) {}

PhAudioChain::~PhAudioChain() = default;

int PhAudioChain::addBus() { return _impl->buses++; }

int PhAudioChain::busCount() const { return _impl->buses; }

void PhAudioChain::addProcess(std::unique_ptr<PhAudioProcessor> processor,
                              int inputBus, int outputBus) {
  if (!processor || inputBus == outputBus)
    return;
  Step step;
  step.kind = Step::Kind::Process;
  step.processor = std::move(processor);
  step.a = inputBus;
  step.b = outputBus;
  _impl->steps.push_back(std::move(step));
}

void PhAudioChain::addSum(int sourceBus, int destinationBus) {
  if (sourceBus == destinationBus)
    return;
  Step step;
  step.kind = Step::Kind::Sum;
  step.a = sourceBus;
  step.b = destinationBus;
  _impl->steps.push_back(std::move(step));
}

void PhAudioChain::addClear(int bus) {
  Step step;
  step.kind = Step::Kind::Clear;
  step.a = bus;
  _impl->steps.push_back(std::move(step));
}

size_t PhAudioChain::stepCount() const { return _impl->steps.size(); }

void PhAudioChain::setInputBus(int bus) { _impl->inputBus = bus; }
void PhAudioChain::setOutputBus(int bus) { _impl->outputBus = bus; }

void PhAudioChain::prepare(const PhAudioProcessSetup &setup) {
  _impl->setup = setup;
  _impl->resize();
  for (Step &step : _impl->steps)
    if (step.processor)
      step.processor->prepare(setup);
}

const PhAudioProcessSetup &PhAudioChain::setup() const { return _impl->setup; }

void PhAudioChain::processInterleaved(float *io, int channels, int frames) {
  if (!io || frames <= 0 || _impl->steps.empty())
    return;
  // A chain prepared for a different width would write outside its buses.
  if (channels != _impl->setup.channels || channels <= 0)
    return;

  const int blockSize = std::max(1, _impl->setup.blockSize);

  for (int offset = 0; offset < frames; offset += blockSize) {
    const int n = std::min(blockSize, frames - offset);
    float *chunk = io + static_cast<size_t>(offset) * channels;

    if (_impl->validBus(_impl->inputBus)) {
      float *const *in = _impl->planes[_impl->inputBus].data();
      for (int c = 0; c < channels; ++c)
        for (int f = 0; f < n; ++f)
          in[c][f] = chunk[f * channels + c];
    }

    for (const Step &step : _impl->steps) {
      switch (step.kind) {
      case Step::Kind::Clear: {
        if (!_impl->validBus(step.a))
          break;
        float *const *bus = _impl->planes[step.a].data();
        for (int c = 0; c < channels; ++c)
          std::fill_n(bus[c], n, 0.0f);
        break;
      }
      case Step::Kind::Sum: {
        if (!_impl->validBus(step.a) || !_impl->validBus(step.b))
          break;
        float *const *src = _impl->planes[step.a].data();
        float *const *dst = _impl->planes[step.b].data();
        for (int c = 0; c < channels; ++c)
          for (int f = 0; f < n; ++f)
            dst[c][f] += src[c][f];
        break;
      }
      case Step::Kind::Process: {
        if (!_impl->validBus(step.a) || !_impl->validBus(step.b))
          break;
        PhAudioProcessBlock block;
        block.input = _impl->planes[step.a].data();
        block.output = _impl->planes[step.b].data();
        block.channels = channels;
        block.frames = n;
        step.processor->process(block);
        break;
      }
      }
    }

    if (_impl->validBus(_impl->outputBus)) {
      float *const *out = _impl->planes[_impl->outputBus].data();
      for (int c = 0; c < channels; ++c)
        for (int f = 0; f < n; ++f)
          chunk[f * channels + c] = out[c][f];
    }
  }
}
