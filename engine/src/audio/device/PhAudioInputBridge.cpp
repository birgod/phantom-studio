#include "audio/device/PhAudioInputBridge.hpp"

#include "audio/device/PhAudioServer.hpp"
#include "audio/dsp/PhAudioClockBridge.hpp"
#include "core/PhLog.hpp"

#include <algorithm>
#include <atomic>
#include <vector>

namespace {
// How much of a device's block is picked apart at a time. The device decides
// how long a block is; this only bounds the staging the capture thread uses.
constexpr int kPickFrames = 1024;
} // namespace

struct PhAudioInputBridge::Impl {
  PhAudioServer *server = nullptr;
  bool onMix = true;
  std::string bus;

  // The capture thread writes it, the thread rendering the mix reads it. As
  // wide as the input, which is some of the device's channels -- so its shape
  // is known before the device is, and does not change when the device does.
  PhAudioClockBridge ring;
  int firstChannel = 0;
  int channels = 1;

  double targetLatency = 0.02; // seconds, kept across an open
  std::vector<float> picked;   // capture thread only
  std::vector<float> staged;   // mix thread only

  // A block that came on the mix's own clock, waiting in `staged` for the
  // read that follows it on the same thread. Mix thread only.
  int directFrames = 0;
  int directAt = 0; // how much of it has been read
  std::atomic<bool> direct{false};
};

PhAudioInputBridge::PhAudioInputBridge() : _impl(std::make_unique<Impl>()) {}

PhAudioInputBridge::~PhAudioInputBridge() { close(); }

bool PhAudioInputBridge::open(PhAudioServer &server, const std::string &input,
                              int firstChannel, int channels, bool onMix) {
  if (_impl->server)
    return true;
  _impl->firstChannel = std::max(0, firstChannel);
  _impl->channels = std::max(1, channels);
  const int rate = server.sampleRate();
  _impl->ring.reset(rate, _impl->channels, _impl->targetLatency);
  _impl->picked.assign(static_cast<size_t>(kPickFrames) * _impl->channels,
                       0.0f);
  _impl->staged.assign(static_cast<size_t>(rate) * _impl->channels, 0.0f);

  _impl->server = &server;
  _impl->onMix = onMix;
  server.addInputListener(this, input);
  if (onMix)
    server.addSource(this, _impl->bus);
  return true;
}

void PhAudioInputBridge::close() {
  if (!_impl->server)
    return;
  // Both return once this is no longer being called, on either thread.
  if (_impl->onMix)
    _impl->server->removeSource(this);
  _impl->server->removeInputListener(this);
  _impl->server = nullptr;
}

bool PhAudioInputBridge::isOpen() const { return _impl->server != nullptr; }

void PhAudioInputBridge::setBus(const std::string &bus) {
  if (_impl->bus == bus)
    return;
  _impl->bus = bus;
  // Adding a source again is how it changes bus.
  if (_impl->server && _impl->onMix)
    _impl->server->addSource(this, _impl->bus);
}

const std::string &PhAudioInputBridge::bus() const { return _impl->bus; }

double PhAudioInputBridge::latency() const { return _impl->ring.latency(); }

void PhAudioInputBridge::setTargetLatency(double seconds) {
  _impl->targetLatency = std::max(0.001, seconds);
  _impl->ring.setTargetLatency(_impl->targetLatency);
}

double PhAudioInputBridge::targetLatency() const {
  return _impl->targetLatency;
}

double PhAudioInputBridge::readRatio() const { return _impl->ring.readRatio(); }

uint64_t PhAudioInputBridge::overrunFrames() const {
  return _impl->ring.overrunFrames();
}

bool PhAudioInputBridge::isDirect() const { return _impl->direct.load(); }

void PhAudioInputBridge::processAudio(const PhAudioBlock &block) {
  const int channels = block.inputChannels;
  if (!block.input || channels <= 0)
    return;

  // On the mix's clock: this is the mix's thread, and the block it is about
  // to render is this one. Nothing to bridge.
  if (block.withMix) {
    const int capacity = static_cast<int>(_impl->staged.size() /
                                          static_cast<size_t>(_impl->channels));
    _impl->directFrames = std::min(block.frames, capacity);
    phPickAudioChannels(block.input, channels, _impl->firstChannel,
                        _impl->staged.data(), _impl->channels,
                        _impl->directFrames);
    _impl->directAt = 0;
    _impl->direct.store(true, std::memory_order_relaxed);
    return;
  }

  _impl->direct.store(false, std::memory_order_relaxed);
  for (int done = 0; done < block.frames;) {
    const int n = std::min(block.frames - done, kPickFrames);
    phPickAudioChannels(block.input + static_cast<size_t>(done) * channels,
                        channels, _impl->firstChannel, _impl->picked.data(),
                        _impl->channels, n);
    _impl->ring.write(_impl->picked.data(), n);
    done += n;
  }
}

int PhAudioInputBridge::read(float *out, int frames, int channels) {
  if (!out || frames <= 0)
    return 0;
  const int width = _impl->channels;

  if (_impl->directFrames > 0) {
    // In one go by the mix, and in smaller blocks by a chain.
    const int produced =
        std::min(frames, _impl->directFrames - _impl->directAt);
    phMapAudioChannels(_impl->staged.data() +
                           static_cast<size_t>(_impl->directAt) * width,
                       width, out, channels, produced);
    _impl->directAt += produced;
    if (_impl->directAt >= _impl->directFrames)
      _impl->directFrames = 0;
    // What the ring held is from before the clocks became one.
    _impl->ring.drain();
    return produced;
  }

  frames = std::min<int>(frames, static_cast<int>(_impl->staged.size() /
                                                  static_cast<size_t>(width)));
  const int produced = _impl->ring.read(_impl->staged.data(), frames);
  // The input's width is its own and the mix's is the bus's.
  phMapAudioChannels(_impl->staged.data(), width, out, channels, produced);
  return produced;
}
