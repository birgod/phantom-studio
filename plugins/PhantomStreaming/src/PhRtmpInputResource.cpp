#include "PhRtmpInputResource.hpp"

#include <asset/PhAssetMeta.hpp>
#include <media/PhMediaService.hpp>
#include <reflection/PhReflection.hpp>
#include "PhRtmpIngest.hpp"

#include <algorithm>

struct PhRtmpInputResource::Impl {
  std::string streamName;
  int port = 1935;
  bool enabled = false;
  std::shared_ptr<PhRtmpIngest> ingest;

  void reset() {
    if (ingest)
      ingest->close();
    ingest.reset();
  }
};

PhRtmpInputResource::PhRtmpInputResource() : _impl(std::make_unique<Impl>()) {
  setServices(
      {std::make_shared<PhMediaService>([this] { return openSource(); })});
}

PhRtmpInputResource::~PhRtmpInputResource() { _impl->reset(); }

void PhRtmpInputResource::onEnable() {
  _impl->enabled = true;
  openSource();
  PhResource::onEnable();
}

void PhRtmpInputResource::onDisable() {
  _impl->enabled = false;
  _impl->reset();
  PhResource::onDisable();
}

std::shared_ptr<PhMediaSource> PhRtmpInputResource::openSource() {
  if (!_impl->ingest)
    _impl->ingest = std::make_shared<PhRtmpIngest>(
        streamName(), static_cast<uint16_t>(_impl->port));
  if (!_impl->ingest->isOpen())
    _impl->ingest->open();
  return _impl->ingest;
}

void PhRtmpInputResource::setStreamName(const std::string &name) {
  if (_impl->streamName == name)
    return;
  _impl->streamName = name;
  if (_impl->ingest) {
    _impl->reset();
    if (_impl->enabled)
      openSource();
  }
  notifyPropertyChanged("streamName");
}

std::string PhRtmpInputResource::streamName() const {
  return _impl->streamName.empty() ? name() : _impl->streamName;
}

void PhRtmpInputResource::setPort(int port) {
  port = std::clamp(port, 1, 65535);
  if (_impl->port == port)
    return;
  _impl->port = port;
  if (_impl->ingest) {
    _impl->reset();
    if (_impl->enabled)
      openSource();
  }
  notifyPropertyChanged("port");
}

int PhRtmpInputResource::port() const { return _impl->port; }

std::string PhRtmpInputResource::url() const {
  return "rtmp://localhost:" + std::to_string(_impl->port) + "/live/" +
         streamName();
}

bool PhRtmpInputResource::isReceiving() const {
  return _impl->ingest && _impl->ingest->isReceiving();
}

uint64_t PhRtmpInputResource::frameCount() const {
  return _impl->ingest ? _impl->ingest->frameCount() : 0;
}

PhVideoFrame PhRtmpInputResource::acquireFrame() const {
  return _impl->ingest ? _impl->ingest->acquireFrame() : PhVideoFrame{};
}

int PhRtmpInputResource::readAudio(float *out, int frames, int channels) {
  return _impl->ingest ? _impl->ingest->readAudio(out, frames, channels) : 0;
}

PH_REGISTRATION {
  PhType<PhRtmpInputResource>("RtmpInputResource")
      .module("Streaming")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::AssetPreview, "media")
      .type_meta(PhMeta::AssetIcon, "broadcast")
      .type_meta(PhMeta::AssetColor, "#e5a50a")
      .property("streamName", &PhRtmpInputResource::streamName,
                &PhRtmpInputResource::setStreamName)
      .property("port", &PhRtmpInputResource::port,
                &PhRtmpInputResource::setPort)
      .readonly_property("url", &PhRtmpInputResource::url);
}
