#include "audio/device/PhAudioOutputLink.hpp"

#include "audio/dsp/PhAudioClockBridge.hpp"

#include <atomic>
#include <chrono>
#include <thread>

namespace {

// The link this thread is in the middle of handing recorded audio out from.
thread_local const void *tlsForwarding = nullptr;

// How far behind the mix a second device runs. Enough to ride out the two
// callbacks falling at unrelated moments; a number to make a setting of when
// somebody has a reason to.
constexpr double kTargetLatency = 0.04;

} // namespace

struct PhAudioOutputLink::Impl {
  PhAudioClockBridge ring;
  // Null until the ring is the shape of the device, for both sides.
  std::atomic<PhAudioClockBridge *> carrying{nullptr};
  PhAudioMeter meter;
  // Who hears what the device records, and how many blocks are on their way
  // there -- counted before the pointer is read, so that clearing it can
  // outwait one that has already been picked up.
  std::atomic<PhAudioCallback *> input{nullptr};
  std::atomic<int> forwarding{0};
  // Last, so it goes first: the device's thread reads the ring.
  std::unique_ptr<PhAudioDevice> device;
};

PhAudioOutputLink::PhAudioOutputLink() : _impl(std::make_unique<Impl>()) {}

PhAudioOutputLink::~PhAudioOutputLink() {
  // Joins the device's thread before the ring it reads is gone.
  _impl->device.reset();
}

void PhAudioOutputLink::attach(std::unique_ptr<PhAudioDevice> device) {
  _impl->device = std::move(device);
  if (!_impl->device)
    return;
  const PhAudioFormat format = _impl->device->format();
  _impl->ring.reset(format.sampleRate, format.channels, kTargetLatency);
  _impl->carrying.store(&_impl->ring);
}

PhAudioDevice *PhAudioOutputLink::device() const { return _impl->device.get(); }

std::unique_ptr<PhAudioDevice> PhAudioOutputLink::releaseDevice() {
  if (_impl->device)
    _impl->device->silence();
  _impl->input.store(nullptr);
  _impl->carrying.store(nullptr);
  return std::move(_impl->device);
}

int PhAudioOutputLink::channels() const {
  return _impl->carrying.load() ? _impl->ring.channels() : 0;
}

bool PhAudioOutputLink::isLost() const {
  return _impl->device && _impl->device->isLost();
}

void PhAudioOutputLink::setInput(PhAudioCallback *input) {
  _impl->input.store(input);
  // Asked from inside the block being handed out: that block is this
  // thread's own.
  if (input || tlsForwarding == this)
    return;
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(1);
  while (_impl->forwarding.load() > 0 &&
         std::chrono::steady_clock::now() < deadline)
    std::this_thread::yield();
}

int PhAudioOutputLink::inputChannels() const {
  return _impl->device ? _impl->device->inputChannels() : 0;
}

PhAudioMeter &PhAudioOutputLink::meter() { return _impl->meter; }

double PhAudioOutputLink::latency() const {
  return _impl->carrying.load() ? _impl->ring.latency() : 0.0;
}

double PhAudioOutputLink::readRatio() const { return _impl->ring.readRatio(); }

void PhAudioOutputLink::write(const float *frames, int frameCount) {
  if (PhAudioClockBridge *ring = _impl->carrying.load())
    ring->write(frames, frameCount);
}

void PhAudioOutputLink::processAudio(const PhAudioBlock &block) {
  if (block.input) {
    _impl->forwarding.fetch_add(1);
    if (PhAudioCallback *input = _impl->input.load()) {
      const void *outer = tlsForwarding;
      tlsForwarding = this;
      PhAudioBlock recorded;
      recorded.input = block.input;
      recorded.inputChannels = block.inputChannels;
      recorded.frames = block.frames;
      input->processAudio(recorded);
      tlsForwarding = outer;
    }
    _impl->forwarding.fetch_sub(1);
  }

  // The buffer arrives silent, and what the ring cannot fill stays that way:
  // before it has primed, and when the mix has stalled.
  PhAudioClockBridge *ring = _impl->carrying.load();
  if (!block.output || !ring || block.outputChannels != ring->channels())
    return;
  ring->read(block.output, block.frames);
}
