#include "audio/dsp/PhAudioChain.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <utility>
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
  int a = -1; // Sum: source. Clear: the buffer.
  int b = -1; // Sum: destination.

  // Process: the buffers of each pin, and once prepared, their channels one
  // after the other and where each pin's begin.
  std::vector<PhAudioChain::Port> inputs;
  std::vector<int> outputs;
  std::vector<const float *> inputPlanes;
  std::vector<float *> outputPlanes;
  std::vector<PhAudioPort> inputPorts;
  std::vector<PhAudioPort> outputPorts;
  uint64_t key = 0;
  int late = 0;

  // The same for its events: where they come from, by pin, and what of several
  // is put together.
  std::vector<std::vector<int>> eventSources;
  std::vector<int> eventOutputs;
  std::vector<std::unique_ptr<PhAudioEventList>> eventsPut;
  std::vector<const PhAudioEventList *> eventInputs;
  std::vector<PhAudioEventList *> eventOutputLists;
  // Who plays into each pin, by key.
  std::vector<std::vector<uint64_t>> players;
  // Those of its pins that are to let go of every note.
  std::vector<char> silences;

  // What it was prepared with: a state is the shape it was made for.
  PhAudioProcessSetup setup;
};

struct Buffer {
  int channels = 0;
  std::vector<float> storage;
  std::vector<float *> planes;
};

// Who plays what comes in over the edge.
constexpr uint64_t kOutside = ~uint64_t{0};

// Whether every sample is a number, looked at without branching so that a block
// costs next to nothing.
bool allNumbers(const float *samples, int count) {
  uint32_t broken = 0;
  for (int i = 0; i < count; ++i)
    broken |= (std::bit_cast<uint32_t>(samples[i]) & 0x7fffffffu) >= 0x7f800000u
                  ? 1u
                  : 0u;
  return broken == 0;
}

} // namespace

struct PhAudioChain::Impl {
  std::vector<Step> steps;
  std::vector<Buffer> buffers;
  std::vector<std::unique_ptr<PhAudioEventList>> events;
  PhAudioProcessSetup setup;
  int inputBuffer = -1;
  int outputBuffer = -1;
  bool addsToInput = false;
  // The steps that have a key, by it: found without searching while the audio
  // thread is changing chains.
  std::vector<std::pair<uint64_t, size_t>> keyed;

  PhAudioChain::Edge edge;

  // Every step, once. `n` is no more than a block.
  void run(int n, const PhAudioTransport &transport);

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

void PhAudioChain::Impl::run(int n, const PhAudioTransport &transport) {
  for (Step &step : steps) {
    switch (step.kind) {
    case Step::Kind::Clear: {
      if (!validBuffer(step.a))
        break;
      Buffer &buffer = buffers[step.a];
      for (int c = 0; c < buffer.channels; ++c)
        std::fill_n(buffer.planes[c], n, 0.0f);
      break;
    }
    case Step::Kind::Sum: {
      if (!validBuffer(step.a) || !validBuffer(step.b))
        break;
      const Buffer &src = buffers[step.a];
      Buffer &dst = buffers[step.b];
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
      PhAudioProcessBlock block;
      block.input = step.inputPlanes.data();
      block.output = step.outputPlanes.data();
      block.inputChannels = static_cast<int>(step.inputPlanes.size());
      block.outputChannels = static_cast<int>(step.outputPlanes.size());
      block.inputPorts = step.inputPorts.data();
      block.outputPorts = step.outputPorts.data();
      block.inputPortCount = static_cast<int>(step.inputPorts.size());
      block.outputPortCount = static_cast<int>(step.outputPorts.size());
      block.frames = n;
      block.transport = transport.heardLate(step.late);
      for (size_t i = 0; i < step.eventSources.size(); ++i) {
        PhAudioEventList &put = *step.eventsPut[i];
        put.clear();
        if (step.silences[i]) {
          step.silences[i] = 0;
          PhAudioEvent silence;
          silence.type = PhAudioEventType::Silence;
          put.add(silence);
        }
        for (const int source : step.eventSources[i])
          put.add(*events[source]);
      }
      for (PhAudioEventList *output : step.eventOutputLists)
        output->clear();
      block.eventInputs = step.eventInputs.data();
      block.eventOutputs = step.eventOutputLists.data();
      block.eventInputCount = static_cast<int>(step.eventInputs.size());
      block.eventOutputCount = static_cast<int>(step.eventOutputLists.size());
      if (step.parameters) {
        step.parameters->read(step.parameterValues.data(),
                              step.parameterValues.size());
        block.params = step.parameterValues.data();
        block.paramCount = static_cast<int>(step.parameterValues.size());
      }
      step.processor->process(block);
      // One sample that is no number would stay in every filter and echo
      // after it for good, and take the bus with it. The node starts over.
      if (!std::ranges::all_of(step.outputPlanes, [n](const float *plane) {
            return allNumbers(plane, n);
          })) {
        for (float *plane : step.outputPlanes)
          std::fill_n(plane, n, 0.0f);
        step.processor->reset();
      }
      break;
    }
    }
  }
}

PhAudioChain::PhAudioChain() : _impl(std::make_unique<Impl>()) {}

PhAudioChain::~PhAudioChain() = default;

int PhAudioChain::addBuffer(int channels) {
  Buffer buffer;
  buffer.channels = std::max(0, channels);
  _impl->buffers.push_back(std::move(buffer));
  return static_cast<int>(_impl->buffers.size()) - 1;
}

int PhAudioChain::addEventBuffer() {
  _impl->events.push_back(std::make_unique<PhAudioEventList>());
  return static_cast<int>(_impl->events.size()) - 1;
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
  addProcess(std::move(processor), std::vector<Port>{Port{inputBuffer}},
             std::vector<int>{outputBuffer}, std::move(parameters));
}

void PhAudioChain::addProcess(
    std::unique_ptr<PhAudioProcessor> processor, std::vector<Port> inputs,
    std::vector<int> outputs,
    std::shared_ptr<const PhAudioParameters> parameters, uint64_t key,
    Events events, int late) {
  if (!processor)
    return;
  for (const int output : outputs) {
    if (!_impl->validBuffer(output))
      return;
    for (const Port &input : inputs)
      if (input.buffer == output)
        return;
  }
  for (const Port &input : inputs)
    if (!_impl->validBuffer(input.buffer))
      return;
  const auto isEvents = [&](int buffer) {
    return buffer >= 0 && buffer < static_cast<int>(_impl->events.size());
  };
  if (!std::ranges::all_of(events.outputs, isEvents))
    return;
  for (const std::vector<int> &sources : events.inputs)
    if (!std::ranges::all_of(sources, isEvents))
      return;

  Step step;
  step.kind = Step::Kind::Process;
  step.processor = std::move(processor);
  step.parameters = std::move(parameters);
  if (step.parameters)
    step.parameterValues.assign(step.parameters->count(), 0.0f);
  step.inputs = std::move(inputs);
  step.outputs = std::move(outputs);
  step.key = key;
  step.late = std::max(late, 0);
  step.eventSources = std::move(events.inputs);
  step.eventOutputs = std::move(events.outputs);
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
void PhAudioChain::setAddsToInput(bool adds) { _impl->addsToInput = adds; }
void PhAudioChain::setEdge(Edge edge) { _impl->edge = std::move(edge); }
const PhAudioChain::Edge &PhAudioChain::edge() const { return _impl->edge; }
bool PhAudioChain::takesInput() const {
  return _impl->validBuffer(_impl->inputBuffer);
}

void PhAudioChain::prepare(const PhAudioProcessSetup &setup) {
  _impl->setup = setup;
  _impl->resize();

  // Each processor is told the widths of the buffers it was wired between, not
  // the device's: a spatialiser prepared for the device's input count would
  // allocate for the wrong shape entirely.
  _impl->keyed.clear();
  for (size_t i = 0; i < _impl->steps.size(); ++i) {
    Step &step = _impl->steps[i];
    if (!step.processor)
      continue;

    step.inputPlanes.clear();
    step.inputPorts.clear();
    for (const Port &input : step.inputs) {
      const Buffer &buffer = _impl->buffers[input.buffer];
      step.inputPorts.push_back({static_cast<int>(step.inputPlanes.size()),
                                 buffer.channels, input.connected});
      step.inputPlanes.insert(step.inputPlanes.end(), buffer.planes.begin(),
                              buffer.planes.end());
    }
    step.outputPlanes.clear();
    step.outputPorts.clear();
    for (const int output : step.outputs) {
      const Buffer &buffer = _impl->buffers[output];
      step.outputPorts.push_back(
          {static_cast<int>(step.outputPlanes.size()), buffer.channels, true});
      step.outputPlanes.insert(step.outputPlanes.end(), buffer.planes.begin(),
                               buffer.planes.end());
    }

    step.eventsPut.clear();
    step.eventInputs.clear();
    step.players.clear();
    for (const std::vector<int> &sources : step.eventSources) {
      step.eventsPut.push_back(std::make_unique<PhAudioEventList>());
      step.eventInputs.push_back(step.eventsPut.back().get());
      std::vector<uint64_t> &players = step.players.emplace_back();
      for (const Step &other : _impl->steps)
        for (const int output : other.eventOutputs)
          if (std::ranges::find(sources, output) != sources.end())
            players.push_back(other.key);
      // And whoever plays into the chain it is in.
      for (const int input : _impl->edge.eventInputs)
        if (std::ranges::find(sources, input) != sources.end())
          players.push_back(kOutside);
      std::ranges::sort(players);
    }
    step.silences.assign(step.eventSources.size(), 0);
    step.eventOutputLists.clear();
    for (const int output : step.eventOutputs)
      step.eventOutputLists.push_back(_impl->events[output].get());

    step.setup = setup;
    step.setup.inputChannels = static_cast<int>(step.inputPlanes.size());
    step.setup.outputChannels = static_cast<int>(step.outputPlanes.size());
    step.processor->prepare(step.setup);
    if (step.key != 0)
      _impl->keyed.emplace_back(step.key, i);
  }
  std::ranges::sort(_impl->keyed);
}

void PhAudioChain::takeOver(PhAudioChain &previous) {
  auto old = previous._impl->keyed.begin();
  const auto oldEnd = previous._impl->keyed.end();
  for (const auto &[key, index] : _impl->keyed) {
    while (old != oldEnd && old->first < key)
      ++old;
    if (old == oldEnd)
      return;
    if (old->first != key)
      continue;
    Step &step = _impl->steps[index];
    Step &from = previous._impl->steps[old->second];
    if (step.setup == from.setup) {
      step.processor->takeOver(*from.processor);
      // Numbers it has not been given yet read as nought, should the first
      // read lose its race.
      if (step.parameterValues.size() == from.parameterValues.size())
        std::ranges::copy(from.parameterValues, step.parameterValues.begin());
      for (size_t i = 0; i < std::min(step.players.size(), from.players.size());
           ++i)
        step.silences[i] =
            from.silences[i] || step.players[i] != from.players[i];
    }
    ++old;
  }
}

const PhAudioProcessSetup &PhAudioChain::setup() const { return _impl->setup; }

bool PhAudioChain::processInterleaved(float *io, int channels, int frames,
                                      const PhAudioTransport &transport) {
  if (!io || frames <= 0 || _impl->steps.empty())
    return false;
  // A program whose ends do not match the device would read or write outside
  // its buffers.
  if (channels <= 0)
    return false;
  if (_impl->validBuffer(_impl->inputBuffer) &&
      _impl->buffers[_impl->inputBuffer].channels != channels)
    return false;
  if (_impl->validBuffer(_impl->outputBuffer) &&
      _impl->buffers[_impl->outputBuffer].channels != channels)
    return false;

  const int blockSize = std::max(1, _impl->setup.blockSize);

  for (int offset = 0; offset < frames; offset += blockSize) {
    const int n = std::min(blockSize, frames - offset);
    float *chunk = io + static_cast<size_t>(offset) * channels;

    if (_impl->validBuffer(_impl->inputBuffer)) {
      float *const *in = _impl->buffers[_impl->inputBuffer].planes.data();
      for (int c = 0; c < channels; ++c)
        for (int f = 0; f < n; ++f)
          in[c][f] = chunk[f * channels + c];
      for (int c = 0; c < channels; ++c)
        if (!allNumbers(in[c], n))
          std::fill_n(in[c], n, 0.0f);
    }

    _impl->run(n, transport.after(offset));

    if (_impl->validBuffer(_impl->outputBuffer)) {
      float *const *out = _impl->buffers[_impl->outputBuffer].planes.data();
      for (int c = 0; c < channels; ++c)
        for (int f = 0; f < n; ++f)
          chunk[f * channels + c] = _impl->addsToInput
                                        ? chunk[f * channels + c] + out[c][f]
                                        : out[c][f];
    }
  }
  return true;
}

float PhAudioChain::processBlock(const PhAudioProcessBlock &block) {
  const int n = std::min(block.frames, _impl->setup.blockSize);
  if (n <= 0)
    return 0.0f;
  const Edge &edge = _impl->edge;

  for (size_t i = 0; i < edge.inputs.size(); ++i) {
    Buffer &buffer = _impl->buffers[edge.inputs[i]];
    const PhAudioPort pin = block.inputPort(static_cast<int>(i));
    for (int c = 0; c < buffer.channels; ++c)
      if (c < pin.channels)
        std::copy_n(block.input[pin.first + c], n, buffer.planes[c]);
      else
        std::fill_n(buffer.planes[c], n, 0.0f);
  }
  for (size_t i = 0; i < edge.eventInputs.size(); ++i) {
    PhAudioEventList &events = *_impl->events[edge.eventInputs[i]];
    events.clear();
    events.add(block.eventsIn(static_cast<int>(i)));
  }

  _impl->run(n, block.transport);

  float highest = 0.0f;
  for (size_t i = 0; i < edge.outputs.size(); ++i) {
    const Buffer &buffer = _impl->buffers[edge.outputs[i]];
    const PhAudioPort pin = block.outputPort(static_cast<int>(i));
    for (int c = 0; c < std::min(buffer.channels, pin.channels); ++c) {
      const float *from = buffer.planes[c];
      float *to = block.output[pin.first + c];
      for (int f = 0; f < n; ++f) {
        highest = std::max(highest, std::abs(from[f]));
        to[f] += from[f];
      }
    }
  }
  for (size_t i = 0; i < edge.eventOutputs.size(); ++i)
    if (PhAudioEventList *out = block.eventsOut(static_cast<int>(i)))
      for (const int source : edge.eventOutputs[i])
        out->add(*_impl->events[source]);
  return highest;
}
