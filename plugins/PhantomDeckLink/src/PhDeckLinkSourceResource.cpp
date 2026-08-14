#include "PhDeckLinkSourceResource.hpp"
#include "PhDeckLinkCapture.hpp"
#include "PhDeckLinkCaptures.hpp"
#include <PhImage.hpp>
#include <PhReflection.hpp>
#include <chrono>

struct PhDeckLinkSourceResource::Impl {
  // The setting lives here rather than in the capture: the capture is shared
  // and only exists while this resource is enabled, but a card can be chosen
  // (and saved) long before anything opens it.
  std::string deviceName;
  std::shared_ptr<PhDeckLinkCapture> capture;
  // A card that was busy or absent may be free later, so opening is retried --
  // but not on every frame.
  std::chrono::steady_clock::time_point nextAttempt{};

  void connect() {
    const auto now = std::chrono::steady_clock::now();
    if (now < nextAttempt)
      return;
    nextAttempt = now + std::chrono::milliseconds(500);
    capture = PhDeckLinkCaptures::acquire(deviceName);
  }

  void disconnect() {
    capture.reset();
    nextAttempt = {};
    PhDeckLinkCaptures::collect();
  }
};

PhDeckLinkSourceResource::PhDeckLinkSourceResource()
    : _impl(std::make_unique<Impl>()) {}

PhDeckLinkSourceResource::~PhDeckLinkSourceResource() = default;

void PhDeckLinkSourceResource::setDeviceName(const std::string &name) {
  if (_impl->deviceName == name)
    return;
  _impl->deviceName = name;
  // Let the old card go before asking for the new one: a capture device is
  // exclusive, so holding both would fail on a machine with one card.
  if (_impl->capture) {
    _impl->disconnect();
    _impl->connect();
  }
  notifyPropertyChanged("deviceName");
}

std::string PhDeckLinkSourceResource::getDeviceName() const {
  return _impl->deviceName;
}

std::string PhDeckLinkSourceResource::getDeviceListStr() const {
  // Newline separated: that is what the property panel splits on.
  std::string list;
  for (const auto &device : phDeckLinkInputDevices()) {
    if (!list.empty())
      list += "\n";
    list += device.name;
  }
  return list;
}

bool PhDeckLinkSourceResource::isCapturing() const {
  return _impl->capture && _impl->capture->isCapturing();
}

std::string PhDeckLinkSourceResource::getSignal() const {
  return _impl->capture ? _impl->capture->describeSignal() : std::string();
}

uint64_t PhDeckLinkSourceResource::frameCount() const {
  return _impl->capture ? _impl->capture->frameCount() : 0;
}

PhVideoFrame PhDeckLinkSourceResource::acquireFrame() const {
  if (!_impl->capture)
    _impl->connect();
  return _impl->capture ? _impl->capture->acquireFrame() : PhVideoFrame{};
}

int PhDeckLinkSourceResource::readAudio(float *out, int frames, int channels) {
  return _impl->capture ? _impl->capture->readAudio(out, frames, channels) : 0;
}

void PhDeckLinkSourceResource::onEnable() {
  _impl->connect();
  PhResource::onEnable();
}

void PhDeckLinkSourceResource::onDisable() {
  _impl->disconnect();
  PhResource::onDisable();
}

PH_REGISTRATION {
  PhType<PhDeckLinkSourceResource>("DeckLinkSourceResource")
      .module("DeckLink")
      .type_meta(PhMeta::Category, "Media")
      .constructor<>()
      .base_class<PhResource>()
      .type_meta(PhMeta::AssetKind, "media")
      .type_meta(PhMeta::AssetIcon, "player-play")
      .type_meta(PhMeta::AssetColor, "#ff9d5c")
      .method("getDeviceListStr", &PhDeckLinkSourceResource::getDeviceListStr)
      .property("deviceName", &PhDeckLinkSourceResource::getDeviceName,
                &PhDeckLinkSourceResource::setDeviceName)
      .meta("options_method", "getDeviceListStr");
}
