#include "PhAudioOutputLink.hpp"
#include "PhAudioClockBridge.hpp"
#include <atomic>

namespace {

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
  _impl->carrying.store(nullptr);
  return std::move(_impl->device);
}

int PhAudioOutputLink::channels() const {
  return _impl->carrying.load() ? _impl->ring.channels() : 0;
}

bool PhAudioOutputLink::isLost() const {
  return _impl->device && _impl->device->isLost();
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

void PhAudioOutputLink::processAudio(const float * /*input*/, float *output,
                                     int frames, int channels) {
  // The buffer arrives silent, and what the ring cannot fill stays that way:
  // before it has primed, and when the mix has stalled.
  PhAudioClockBridge *ring = _impl->carrying.load();
  if (!output || !ring || channels != ring->channels())
    return;
  ring->read(output, frames);
}
