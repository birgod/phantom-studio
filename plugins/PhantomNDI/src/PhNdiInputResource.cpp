#include "PhNdiInputResource.hpp"

#include <asset/PhAssetMeta.hpp>
#include <core/PhImage.hpp>
#include <media/PhMediaService.hpp>
#include <reflection/PhReflection.hpp>
#include "PhNdiReceiver.hpp"
#include "PhNdiSources.hpp"

#include <chrono>

struct PhNdiInputResource::Impl {
  std::string sourceName;
  std::shared_ptr<PhNdiReceiver> receiver;
  // A sender that is not on the network yet will be later, so connecting is
  // retried -- but from the render path, so not on every frame. Discovery is
  // cheap now; opening a receiver is not.
  std::chrono::steady_clock::time_point nextAttempt{};

  void connect() {
    const auto now = std::chrono::steady_clock::now();
    if (now < nextAttempt)
      return;
    nextAttempt = now + std::chrono::milliseconds(500);
    receiver = PhNdiSources::acquire(sourceName);
  }
  void disconnect() {
    receiver.reset();
    nextAttempt = {};
    PhNdiSources::collect();
  }
};

PhNdiInputResource::PhNdiInputResource() : _impl(std::make_unique<Impl>()) {
  // Read as a media source (sound and timecode with the picture), not as a
  // sensor.
  setServices(
      {std::make_shared<PhMediaService>([this] { return openSource(); })});
}

PhNdiInputResource::~PhNdiInputResource() = default;

void PhNdiInputResource::setSourceName(const std::string &name) {
  if (_impl->sourceName == name)
    return;
  _impl->sourceName = name;
  // Let the old stream go before asking for the new one, so switching sources
  // never holds both open.
  if (_impl->receiver) {
    _impl->disconnect();
    _impl->connect();
  }
  notifyPropertyChanged("sourceName");
}

std::string PhNdiInputResource::sourceName() const { return _impl->sourceName; }

std::string PhNdiInputResource::sourceOptions() const {
  // Newline separated: that is what the property panel splits on. A comma
  // makes the whole list one option, which then gets set as the value.
  std::string list;
  for (const auto &name : PhNdiSources::available()) {
    if (!list.empty())
      list += "\n";
    list += name;
  }
  return list;
}

bool PhNdiInputResource::isReceiving() const {
  return _impl->receiver && _impl->receiver->isReceiving();
}

uint64_t PhNdiInputResource::frameCount() const {
  return _impl->receiver ? _impl->receiver->frameCount() : 0;
}

PhVideoFrame PhNdiInputResource::acquireFrame() const {
  // A sender that was absent when this was enabled may be here now, so keep
  // asking rather than deciding once that there is nothing to show.
  if (!_impl->receiver)
    _impl->connect();
  return _impl->receiver ? _impl->receiver->acquireFrame() : PhVideoFrame{};
}

std::shared_ptr<PhMediaSource> PhNdiInputResource::openSource() {
  // Keep trying to connect for the same reason acquireFrame() does: a sender
  // absent when this was enabled may be on the network now.
  if (!_impl->receiver)
    _impl->connect();
  return _impl->receiver;
}

int PhNdiInputResource::readAudio(float *out, int frames, int channels) {
  return _impl->receiver ? _impl->receiver->readAudio(out, frames, channels)
                         : 0;
}

void PhNdiInputResource::onEnable() {
  // A connection is a copy of the stream over the network, so it is open only
  // while something is actually using this resource.
  _impl->connect();
  PhResource::onEnable();
}

void PhNdiInputResource::onDisable() {
  _impl->disconnect();
  PhResource::onDisable();
}

PH_REGISTRATION {
  PhType<PhNdiInputResource>("NdiInputResource")
      .module("NDI")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::AssetPreview, "media")
      .type_meta(PhMeta::AssetIcon, "share-2")
      .type_meta(PhMeta::AssetColor, "#4fc1ff")
      .method("sourceOptions", &PhNdiInputResource::sourceOptions)
      .property("sourceName", &PhNdiInputResource::sourceName,
                &PhNdiInputResource::setSourceName)
      .meta(PhMeta::OptionsMethod, "sourceOptions");
}
