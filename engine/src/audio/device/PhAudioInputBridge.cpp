#include "PhAudioInputBridge.hpp"
#include "PhAudioClockBridge.hpp"
#include "PhAudioServer.hpp"
#include "PhLog.hpp"
#include <algorithm>
#include <atomic>
#include <vector>

struct PhAudioInputBridge::Impl {
  PhAudioServer *server = nullptr;
  std::unique_ptr<PhAudioDevice> device;

  // The capture thread writes it, the thread rendering the mix reads it.
  PhAudioClockBridge ring;
  // Null until the ring is the shape of the device that feeds it. The device
  // starts calling back before open() has it to ask how wide it is, so the
  // callback goes through this rather than straight to a ring that may be
  // about to be resized under it.
  std::atomic<PhAudioClockBridge *> feeding{nullptr};

  double targetLatency = 0.02; // seconds, kept across an open
  // One block at the device's width, before it is fitted to the mix's. Mix
  // thread only.
  std::vector<float> staged;
};

PhAudioInputBridge::PhAudioInputBridge() : _impl(std::make_unique<Impl>()) {}

PhAudioInputBridge::~PhAudioInputBridge() { close(); }

bool PhAudioInputBridge::open(PhAudioServer &server,
                              const std::string &deviceId) {
  if (_impl->device)
    return true;

  PhAudioDeviceDesc desc;
  desc.direction = PhAudioDirection::Capture;
  desc.format = server.format();
  desc.deviceId = deviceId;
  desc.callback = this;

  _impl->device = server.openDevice(desc);
  if (!_impl->device) {
    PH_LOG_WARN("PhAudioInputBridge: no recording device");
    return false;
  }

  // Shaped after the device has said what it is: a capture device has the
  // channels its hardware has, whatever was asked.
  const PhAudioFormat format = _impl->device->format();
  _impl->ring.reset(format.sampleRate, format.channels, _impl->targetLatency);
  _impl->staged.assign(static_cast<size_t>(format.sampleRate) *
                           static_cast<size_t>(std::max(1, format.channels)),
                       0.0f);
  _impl->feeding.store(&_impl->ring);

  _impl->server = &server;
  server.addSource(this);
  return true;
}

void PhAudioInputBridge::close() {
  // Unregister before dropping the device: the output thread must stop reading
  // the ring before the capture thread stops filling it.
  if (_impl->server)
    _impl->server->removeSource(this);
  _impl->server = nullptr;
  _impl->device.reset();
  _impl->feeding.store(nullptr);
}

bool PhAudioInputBridge::isOpen() const { return _impl->device != nullptr; }

PhAudioDevice *PhAudioInputBridge::getInputDevice() const {
  return _impl->device.get();
}

double PhAudioInputBridge::latency() const {
  return _impl->feeding.load() ? _impl->ring.latency() : 0.0;
}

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

void PhAudioInputBridge::processAudio(const float *input, float * /*output*/,
                                      int frames, int channels) {
  PhAudioClockBridge *ring = _impl->feeding.load();
  if (!input || !ring || channels != ring->channels())
    return;
  ring->write(input, frames);
}

int PhAudioInputBridge::read(float *out, int frames, int channels) {
  PhAudioClockBridge *ring = _impl->feeding.load();
  if (!out || !ring || frames <= 0)
    return 0;
  const int inChannels = ring->channels();
  frames =
      std::min<int>(frames, static_cast<int>(_impl->staged.size() /
                                             static_cast<size_t>(inChannels)));
  const int produced = ring->read(_impl->staged.data(), frames);
  // The device's width is the hardware's and the mix's is the bus's.
  phMapAudioChannels(_impl->staged.data(), inChannels, out, channels, produced);
  return produced;
}
