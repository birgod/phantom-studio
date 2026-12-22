#include "audio/dsp/PhAudioNativeProcessor.hpp"

#include <algorithm>
#include <utility>

struct PhAudioNativeProcessor::Impl {
  PhAudioNativeProcessorApi api;
  void *state = nullptr;

  // The shape the state was made for. A processor is built for a place in the
  // chain, and prepare() with a different shape means it is in a different
  // place, so the state is remade rather than told to cope.
  PhAudioProcessSetup setup;
  bool created = false;

  void destroy() {
    if (created && state && api.destroy)
      api.destroy(state);
    state = nullptr;
    created = false;
  }

  void create(const PhAudioProcessSetup &next) {
    destroy();
    setup = next;
    if (!api.isComplete())
      return;
    state = api.create(api.context, setup.sampleRate, setup.blockSize,
                       setup.inputChannels, setup.outputChannels);
    created = state != nullptr;
  }
};

PhAudioNativeProcessor::PhAudioNativeProcessor(
    const PhAudioNativeProcessorApi &api)
    : _impl(std::make_unique<Impl>()) {
  _impl->api = api;
}

PhAudioNativeProcessor::~PhAudioNativeProcessor() { _impl->destroy(); }

bool PhAudioNativeProcessor::isValid() const { return _impl->created; }

void PhAudioNativeProcessor::prepare(const PhAudioProcessSetup &setup) {
  if (_impl->created && _impl->api.prepare &&
      setup.sampleRate == _impl->setup.sampleRate &&
      setup.blockSize == _impl->setup.blockSize &&
      setup.inputChannels == _impl->setup.inputChannels &&
      setup.outputChannels == _impl->setup.outputChannels) {
    _impl->api.prepare(_impl->state, setup.sampleRate, setup.blockSize,
                       setup.inputChannels, setup.outputChannels);
    return;
  }

  _impl->create(setup);
  if (_impl->created && _impl->api.prepare)
    _impl->api.prepare(_impl->state, setup.sampleRate, setup.blockSize,
                       setup.inputChannels, setup.outputChannels);
}

void PhAudioNativeProcessor::process(const PhAudioProcessBlock &block) {
  if (_impl->created) {
    _impl->api.process(_impl->state, block.input, block.inputChannels,
                       block.output, block.outputChannels, block.frames,
                       block.params, block.paramCount);
    return;
  }

  // Nothing on the far side: pass through. One step that does nothing is a
  // patch a person can still hear their way around; a silent one is not.
  const int channels = std::min(block.inputChannels, block.outputChannels);
  for (int c = 0; c < channels; ++c)
    for (int f = 0; f < block.frames; ++f)
      block.output[c][f] = block.input[c][f];
  for (int c = channels; c < block.outputChannels; ++c)
    std::fill_n(block.output[c], block.frames, 0.0f);
}

// The state is the far side's, so it changes hands whole -- and only between
// two that would have made it with the same code.
void PhAudioNativeProcessor::takeOver(PhAudioProcessor &previous) {
  auto *from = dynamic_cast<PhAudioNativeProcessor *>(&previous);
  if (!from || !_impl->created || !from->_impl->created)
    return;
  const PhAudioNativeProcessorApi &mine = _impl->api;
  const PhAudioNativeProcessorApi &theirs = from->_impl->api;
  if (mine.context == theirs.context && mine.create == theirs.create &&
      mine.destroy == theirs.destroy && mine.process == theirs.process &&
      _impl->setup == from->_impl->setup)
    std::swap(_impl->state, from->_impl->state);
}

void PhAudioNativeProcessor::reset() {
  if (_impl->created && _impl->api.reset)
    _impl->api.reset(_impl->state);
}
