#include "PhAjaInputResource.hpp"
#include "PhAjaCapture.hpp"
#include "PhAjaCaptures.hpp"

#include <PhReflection.hpp>

#include <algorithm>
#include <chrono>

struct PhAjaInputResource::Impl {
  std::string deviceReference;
  int channel = 0;
  std::shared_ptr<PhAjaCapture> capture;
  std::chrono::steady_clock::time_point nextAttempt{};

  void connect() {
    const auto now = std::chrono::steady_clock::now();
    if (now < nextAttempt)
      return;
    nextAttempt = now + std::chrono::milliseconds(500);
    capture = PhAjaCaptures::acquire(deviceReference, channel);
  }

  void disconnect() {
    capture.reset();
    nextAttempt = {};
    PhAjaCaptures::collect();
  }
};

PhAjaInputResource::PhAjaInputResource() : _impl(std::make_unique<Impl>()) {}

PhAjaInputResource::~PhAjaInputResource() = default;

void PhAjaInputResource::setDeviceReference(const std::string &reference) {
  if (_impl->deviceReference == reference)
    return;
  _impl->deviceReference = reference;
  if (_impl->capture) {
    _impl->disconnect();
    _impl->connect();
  }
  notifyPropertyChanged("deviceReference");
}

std::string PhAjaInputResource::getDeviceReference() const {
  return _impl->deviceReference;
}

std::string PhAjaInputResource::getDeviceListStr() const {
  std::string list;
  for (const auto &device : phAjaInputDevices()) {
    if (!list.empty())
      list += "\n";
    list += device.reference;
  }
  return list;
}

void PhAjaInputResource::setChannel(int channel) {
  channel = std::clamp(channel, 0, static_cast<int>(NTV2_MAX_NUM_CHANNELS) - 1);
  if (_impl->channel == channel)
    return;
  _impl->channel = channel;
  if (_impl->capture) {
    _impl->disconnect();
    _impl->connect();
  }
  notifyPropertyChanged("channel");
}

int PhAjaInputResource::getChannel() const { return _impl->channel; }

bool PhAjaInputResource::isCapturing() const {
  return _impl->capture && _impl->capture->isOpen();
}

std::string PhAjaInputResource::getSignal() const {
  return _impl->capture ? _impl->capture->describeSignal() : std::string();
}

uint64_t PhAjaInputResource::frameCount() const {
  return _impl->capture ? _impl->capture->frameCount() : 0;
}

PhVideoFrame PhAjaInputResource::acquireFrame() const {
  if (!_impl->capture)
    _impl->connect();
  return _impl->capture ? _impl->capture->acquireFrame() : PhVideoFrame{};
}

int PhAjaInputResource::readAudio(float *out, int frames, int channels) {
  return _impl->capture ? _impl->capture->readAudio(out, frames, channels) : 0;
}

std::shared_ptr<PhMediaSource> PhAjaInputResource::openSource() {
  if (!_impl->capture)
    _impl->connect();
  return _impl->capture;
}

void PhAjaInputResource::onEnable() {
  _impl->connect();
  PhResource::onEnable();
}

void PhAjaInputResource::onDisable() {
  _impl->disconnect();
  PhResource::onDisable();
}

PH_REGISTRATION {
  PhType<PhAjaInputResource>("AjaInputResource")
      .module("AJANTV2")
      .constructor<>()
      .base_class<PhMediaResource>()
      .type_meta(PhMeta::AssetIcon, "player-play")
      .type_meta(PhMeta::AssetColor, "#d52b1e")
      .method("getDeviceListStr", &PhAjaInputResource::getDeviceListStr)
      .property("deviceReference", &PhAjaInputResource::getDeviceReference,
                &PhAjaInputResource::setDeviceReference)
      .meta("options_method", "getDeviceListStr")
      .property("channel", &PhAjaInputResource::getChannel,
                &PhAjaInputResource::setChannel)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, static_cast<int>(NTV2_MAX_NUM_CHANNELS) - 1);
}
