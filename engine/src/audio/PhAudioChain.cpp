#include "PhAudioChain.hpp"
#include <algorithm>
#include <vector>

namespace {

struct Step {
  enum class Kind { Process, Sum, Clear };
  Kind kind = Kind::Clear;
  std::unique_ptr<PhAudioProcessor> processor;
  std::shared_ptr<const PhAudioParameters> parameters;
  // The step's own copy of the parameters, taken once per block. It persists
  // across blocks so a read that lost a race leaves the last good set in place
  // rather than a hole.
  std::vector<float> parameterValues;
  int a = -1; // Process: input bus. Sum: source. Clear: the bus.
  int b = -1; // Process: output bus. Sum: destination.
};

struct Bus {
  int channels = 0;
  std::vector<float> storage;
  std::vector<float *> planes;
};

} // namespace

struct PhAudioChain::Impl {
  std::vector<Step> steps;
  std::vector<Bus> buses;
  PhAudioProcessSetup setup;
  int inputBus = -1;
  int outputBus = -1;

  bool validBus(int bus) const {
    return bus >= 0 && bus < static_cast<int>(buses.size());
  }

  void resize() {
    const size_t frames = static_cast<size_t>(std::max(0, setup.blockSize));
    for (Bus &bus : buses) {
      const size_t channels = static_cast<size_t>(std::max(0, bus.channels));
      bus.storage.assign(channels * frames, 0.0f);
      bus.planes.resize(channels);
      for (size_t c = 0; c < channels; ++c)
        bus.planes[c] = bus.storage.data() + c * frames;
    }
  }
};

PhAudioChain::PhAudioChain() : _impl(std::make_unique<Impl>()) {}

PhAudioChain::~PhAudioChain() = default;

int PhAudioChain::addBus(int channels) {
  Bus bus;
  bus.channels = std::max(0, channels);
  _impl->buses.push_back(std::move(bus));
  return static_cast<int>(_impl->buses.size()) - 1;
}

int PhAudioChain::busCount() const {
  return static_cast<int>(_impl->buses.size());
}

int PhAudioChain::busChannels(int bus) const {
  return _impl->validBus(bus) ? _impl->buses[bus].channels : 0;
}

void PhAudioChain::addProcess(
    std::unique_ptr<PhAudioProcessor> processor, int inputBus, int outputBus,
    std::shared_ptr<const PhAudioParameters> parameters) {
  if (!processor || inputBus == outputBus)
    return;
  Step step;
  step.kind = Step::Kind::Process;
  step.processor = std::move(processor);
  step.parameters = std::move(parameters);
  if (step.parameters)
    step.parameterValues.assign(step.parameters->count(), 0.0f);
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

  // Each processor is told the widths of the buses it was wired between, not
  // the device's: a spatialiser prepared for the device's input count would
  // allocate for the wrong shape entirely.
  for (Step &step : _impl->steps) {
    if (!step.processor)
      continue;
    PhAudioProcessSetup own = setup;
    own.inputChannels = busChannels(step.a);
    own.outputChannels = busChannels(step.b);
    step.processor->prepare(own);
  }
}

const PhAudioProcessSetup &PhAudioChain::setup() const { return _impl->setup; }

void PhAudioChain::processInterleaved(float *io, int channels, int frames) {
  if (!io || frames <= 0 || _impl->steps.empty())
    return;
  // A program whose ends do not match the device would read or write outside
  // its buses.
  if (channels <= 0)
    return;
  if (_impl->validBus(_impl->inputBus) &&
      _impl->buses[_impl->inputBus].channels != channels)
    return;
  if (_impl->validBus(_impl->outputBus) &&
      _impl->buses[_impl->outputBus].channels != channels)
    return;

  const int blockSize = std::max(1, _impl->setup.blockSize);

  for (int offset = 0; offset < frames; offset += blockSize) {
    const int n = std::min(blockSize, frames - offset);
    float *chunk = io + static_cast<size_t>(offset) * channels;

    if (_impl->validBus(_impl->inputBus)) {
      float *const *in = _impl->buses[_impl->inputBus].planes.data();
      for (int c = 0; c < channels; ++c)
        for (int f = 0; f < n; ++f)
          in[c][f] = chunk[f * channels + c];
    }

    for (Step &step : _impl->steps) {
      switch (step.kind) {
      case Step::Kind::Clear: {
        if (!_impl->validBus(step.a))
          break;
        Bus &bus = _impl->buses[step.a];
        for (int c = 0; c < bus.channels; ++c)
          std::fill_n(bus.planes[c], n, 0.0f);
        break;
      }
      case Step::Kind::Sum: {
        if (!_impl->validBus(step.a) || !_impl->validBus(step.b))
          break;
        const Bus &src = _impl->buses[step.a];
        Bus &dst = _impl->buses[step.b];
        if (src.channels == 1) {
          // One channel is a position, not a left: it belongs everywhere.
          for (int c = 0; c < dst.channels; ++c)
            for (int f = 0; f < n; ++f)
              dst.planes[c][f] += src.planes[0][f];
          break;
        }
        const int shared = std::min(src.channels, dst.channels);
        for (int c = 0; c < shared; ++c)
          for (int f = 0; f < n; ++f)
            dst.planes[c][f] += src.planes[c][f];
        break;
      }
      case Step::Kind::Process: {
        if (!_impl->validBus(step.a) || !_impl->validBus(step.b))
          break;
        PhAudioProcessBlock block;
        block.input = _impl->buses[step.a].planes.data();
        block.output = _impl->buses[step.b].planes.data();
        block.inputChannels = _impl->buses[step.a].channels;
        block.outputChannels = _impl->buses[step.b].channels;
        block.frames = n;
        if (step.parameters) {
          step.parameters->read(step.parameterValues.data(),
                                step.parameterValues.size());
          block.params = step.parameterValues.data();
          block.paramCount = static_cast<int>(step.parameterValues.size());
        }
        step.processor->process(block);
        break;
      }
      }
    }

    if (_impl->validBus(_impl->outputBus)) {
      float *const *out = _impl->buses[_impl->outputBus].planes.data();
      for (int c = 0; c < channels; ++c)
        for (int f = 0; f < n; ++f)
          chunk[f * channels + c] = out[c][f];
    }
  }
}
