#include "audio/dsp/PhAudioChain.hpp"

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
  int a = -1; // Process: input buffer. Sum: source. Clear: the buffer.
  int b = -1; // Process: output buffer. Sum: destination.
};

struct Buffer {
  int channels = 0;
  std::vector<float> storage;
  std::vector<float *> planes;
};

} // namespace

struct PhAudioChain::Impl {
  std::vector<Step> steps;
  std::vector<Buffer> buffers;
  PhAudioProcessSetup setup;
  int inputBuffer = -1;
  int outputBuffer = -1;

  bool validBuffer(int buffer) const {
    return buffer >= 0 && buffer < static_cast<int>(buffers.size());
  }

  void resize() {
    const size_t frames = static_cast<size_t>(std::max(0, setup.blockSize));
    for (Buffer &buffer : buffers) {
      const size_t channels = static_cast<size_t>(std::max(0, buffer.channels));
      buffer.storage.assign(channels * frames, 0.0f);
      buffer.planes.resize(channels);
      for (size_t c = 0; c < channels; ++c)
        buffer.planes[c] = buffer.storage.data() + c * frames;
    }
  }
};

PhAudioChain::PhAudioChain() : _impl(std::make_unique<Impl>()) {}

PhAudioChain::~PhAudioChain() = default;

int PhAudioChain::addBuffer(int channels) {
  Buffer buffer;
  buffer.channels = std::max(0, channels);
  _impl->buffers.push_back(std::move(buffer));
  return static_cast<int>(_impl->buffers.size()) - 1;
}

int PhAudioChain::bufferCount() const {
  return static_cast<int>(_impl->buffers.size());
}

int PhAudioChain::bufferChannels(int buffer) const {
  return _impl->validBuffer(buffer) ? _impl->buffers[buffer].channels : 0;
}

void PhAudioChain::addProcess(
    std::unique_ptr<PhAudioProcessor> processor, int inputBuffer,
    int outputBuffer, std::shared_ptr<const PhAudioParameters> parameters) {
  if (!processor || inputBuffer == outputBuffer)
    return;
  Step step;
  step.kind = Step::Kind::Process;
  step.processor = std::move(processor);
  step.parameters = std::move(parameters);
  if (step.parameters)
    step.parameterValues.assign(step.parameters->count(), 0.0f);
  step.a = inputBuffer;
  step.b = outputBuffer;
  _impl->steps.push_back(std::move(step));
}

void PhAudioChain::addSum(int sourceBuffer, int destinationBuffer) {
  if (sourceBuffer == destinationBuffer)
    return;
  Step step;
  step.kind = Step::Kind::Sum;
  step.a = sourceBuffer;
  step.b = destinationBuffer;
  _impl->steps.push_back(std::move(step));
}

void PhAudioChain::addClear(int buffer) {
  Step step;
  step.kind = Step::Kind::Clear;
  step.a = buffer;
  _impl->steps.push_back(std::move(step));
}

size_t PhAudioChain::stepCount() const { return _impl->steps.size(); }

void PhAudioChain::setInputBuffer(int buffer) { _impl->inputBuffer = buffer; }
void PhAudioChain::setOutputBuffer(int buffer) { _impl->outputBuffer = buffer; }

void PhAudioChain::prepare(const PhAudioProcessSetup &setup) {
  _impl->setup = setup;
  _impl->resize();

  // Each processor is told the widths of the buffers it was wired between, not
  // the device's: a spatialiser prepared for the device's input count would
  // allocate for the wrong shape entirely.
  for (Step &step : _impl->steps) {
    if (!step.processor)
      continue;
    PhAudioProcessSetup own = setup;
    own.inputChannels = bufferChannels(step.a);
    own.outputChannels = bufferChannels(step.b);
    step.processor->prepare(own);
  }
}

const PhAudioProcessSetup &PhAudioChain::setup() const { return _impl->setup; }

void PhAudioChain::processInterleaved(float *io, int channels, int frames) {
  if (!io || frames <= 0 || _impl->steps.empty())
    return;
  // A program whose ends do not match the device would read or write outside
  // its buffers.
  if (channels <= 0)
    return;
  if (_impl->validBuffer(_impl->inputBuffer) &&
      _impl->buffers[_impl->inputBuffer].channels != channels)
    return;
  if (_impl->validBuffer(_impl->outputBuffer) &&
      _impl->buffers[_impl->outputBuffer].channels != channels)
    return;

  const int blockSize = std::max(1, _impl->setup.blockSize);

  for (int offset = 0; offset < frames; offset += blockSize) {
    const int n = std::min(blockSize, frames - offset);
    float *chunk = io + static_cast<size_t>(offset) * channels;

    if (_impl->validBuffer(_impl->inputBuffer)) {
      float *const *in = _impl->buffers[_impl->inputBuffer].planes.data();
      for (int c = 0; c < channels; ++c)
        for (int f = 0; f < n; ++f)
          in[c][f] = chunk[f * channels + c];
    }

    for (Step &step : _impl->steps) {
      switch (step.kind) {
      case Step::Kind::Clear: {
        if (!_impl->validBuffer(step.a))
          break;
        Buffer &buffer = _impl->buffers[step.a];
        for (int c = 0; c < buffer.channels; ++c)
          std::fill_n(buffer.planes[c], n, 0.0f);
        break;
      }
      case Step::Kind::Sum: {
        if (!_impl->validBuffer(step.a) || !_impl->validBuffer(step.b))
          break;
        const Buffer &src = _impl->buffers[step.a];
        Buffer &dst = _impl->buffers[step.b];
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
        if (!_impl->validBuffer(step.a) || !_impl->validBuffer(step.b))
          break;
        PhAudioProcessBlock block;
        block.input = _impl->buffers[step.a].planes.data();
        block.output = _impl->buffers[step.b].planes.data();
        block.inputChannels = _impl->buffers[step.a].channels;
        block.outputChannels = _impl->buffers[step.b].channels;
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

    if (_impl->validBuffer(_impl->outputBuffer)) {
      float *const *out = _impl->buffers[_impl->outputBuffer].planes.data();
      for (int c = 0; c < channels; ++c)
        for (int f = 0; f < n; ++f)
          chunk[f * channels + c] = out[c][f];
    }
  }
}
