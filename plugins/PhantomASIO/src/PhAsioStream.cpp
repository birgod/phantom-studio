#include "PhAsioStream.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <thread>

namespace {

int64_t now() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

} // namespace

PhAsioStream::PhAsioStream(std::unique_ptr<PhAsioDriver> driver,
                           PhAudioCallback *callback)
    : _driver(std::move(driver)), _name(_driver->name()), _callback(callback) {}

std::unique_ptr<PhAsioStream>
PhAsioStream::open(std::unique_ptr<PhAsioDriver> driver,
                   const PhAudioDeviceDesc &desc, std::string *error) {
  if (!driver || !desc.callback)
    return nullptr;
  std::unique_ptr<PhAsioStream> stream(
      new PhAsioStream(std::move(driver), desc.callback));
  if (!stream->begin(desc, error))
    return nullptr;
  return stream;
}

bool PhAsioStream::begin(const PhAudioDeviceDesc &desc, std::string *error) {
  const auto fail = [&](std::string why) {
    if (error)
      *error = std::move(why);
    return false;
  };
  const bool plays = desc.direction != PhAudioDirection::Capture;
  const bool records = desc.direction != PhAudioDirection::Playback;

  int inputs = 0;
  int outputs = 0;
  if (!_driver->channelCounts(&inputs, &outputs))
    return fail("it did not say how many channels it has");
  if (plays && outputs <= 0)
    return fail("it has no outputs");
  if (records && inputs <= 0)
    return fail("it has no inputs");
  _inputs = records ? inputs : 0;
  _outputs = plays ? outputs : 0;

  // The driver keeps the rate it is at unless it can be given the one asked
  // for. Whichever it ends up at is what is reported: the driver's rate is
  // the hardware's, and nothing here converts.
  const double wanted = desc.format.sampleRate;
  double rate = _driver->sampleRate();
  if (wanted > 0 && rate != wanted && _driver->canSampleRate(wanted) &&
      _driver->setSampleRate(wanted))
    rate = _driver->sampleRate();
  if (rate <= 0)
    return fail("it has no clock (is it slaved to an input with no signal?)");

  PhAsioDriver::BufferSizes sizes;
  if (!_driver->bufferSizes(&sizes))
    return fail("it did not say what buffer sizes it has");
  const int frames =
      phAsioPickBufferSize(desc.format.blockSize, sizes.minimum, sizes.maximum,
                           sizes.preferred, sizes.granularity);
  if (frames <= 0)
    return fail("it offered no buffer size");

  for (int c = 0; c < _inputs; ++c)
    _channels.push_back({true, c});
  for (int c = 0; c < _outputs; ++c)
    _channels.push_back({false, c});
  if (!_driver->createBuffers(_channels, frames, this))
    return fail(_driver->errorMessage());

  for (const PhAsioDriver::Channel &channel : _channels) {
    const PhAsioSampleType type =
        _driver->sampleType(channel.input, channel.index);
    if (type == PhAsioSampleType::Unsupported || !channel.halves[0] ||
        !channel.halves[1]) {
      _driver->disposeBuffers();
      return fail(std::string(channel.input ? "input " : "output ") +
                  std::to_string(channel.index + 1) +
                  " is in a sample format this plugin does not carry");
    }
    _types.push_back(type);
  }

  _format.sampleRate = static_cast<int>(rate + 0.5);
  _format.channels = plays ? _outputs : _inputs;
  _format.blockSize = frames;
  _input.assign(static_cast<size_t>(frames) * std::max(1, _inputs), 0.0f);
  _output.assign(static_cast<size_t>(frames) * std::max(1, _outputs), 0.0f);

  _lastBlock.store(now());
  _open = true;
  if (!_driver->start()) {
    _open = false;
    _driver->disposeBuffers();
    return fail(_driver->errorMessage());
  }
  return true;
}

PhAsioStream::~PhAsioStream() {
  silence();
  if (_open) {
    _driver->stop();
    _driver->disposeBuffers();
  }
}

void PhAsioStream::silence() {
  _callback.store(nullptr);
  while (_calling.load() > 0)
    std::this_thread::yield();
  _driver->retire();
}

// Two seconds without a block is not a slow driver: its largest buffer is a
// fraction of that. Most say they are going; one that was unplugged may not.
bool PhAsioStream::isLost() const {
  return _open && (_reset.load() || now() - _lastBlock.load() > 2000);
}

void PhAsioStream::resetRequested() { _reset.store(true); }

void PhAsioStream::sampleRateChanged(double rate) {
  if (static_cast<int>(rate + 0.5) != _format.sampleRate)
    _reset.store(true);
}

void PhAsioStream::bufferSwitch(int half) {
  if (!_open || half < 0 || half > 1)
    return;
  _lastBlock.store(now(), std::memory_order_relaxed);
  const int frames = _format.blockSize;

  _calling.fetch_add(1);
  PhAudioCallback *callback = _callback.load();
  if (callback) {
    for (int c = 0; c < _inputs; ++c)
      phAsioToFloat(_types[static_cast<size_t>(c)],
                    _channels[static_cast<size_t>(c)].halves[half],
                    _input.data() + c, _inputs, frames);

    PhAudioBlock block;
    block.frames = frames;
    if (_inputs > 0) {
      block.input = _input.data();
      block.inputChannels = _inputs;
    }
    if (_outputs > 0) {
      std::fill(_output.begin(), _output.end(), 0.0f);
      block.output = _output.data();
      block.outputChannels = _outputs;
    }
    callback->processAudio(block);
  }

  // Every output half is written every time. The driver plays whatever is in
  // it, so one left alone would repeat its last block for as long as nothing
  // is being played -- a buzz at the buffer rate.
  for (int c = 0; c < _outputs; ++c) {
    const size_t at = static_cast<size_t>(_inputs + c);
    if (callback)
      phAsioFromFloat(_types[at], _output.data() + c, _outputs,
                      _channels[at].halves[half], frames);
    else
      std::memset(_channels[at].halves[half], 0,
                  static_cast<size_t>(frames) *
                      phAsioBytesPerSample(_types[at]));
  }
  _calling.fetch_sub(1);

  if (_outputs > 0 && _outputReady)
    _outputReady = _driver->outputReady();
}
