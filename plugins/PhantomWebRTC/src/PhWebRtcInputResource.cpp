#include "PhWebRtcInputResource.hpp"

#include <media/PhMediaService.hpp>
#include <reflection/PhReflection.hpp>
#include "PhWebRtcIngest.hpp"
#include "PhWebRtcServer.hpp"

#include <algorithm>
#include <sstream>

namespace {

std::vector<std::string> splitList(const std::string &text) {
  std::vector<std::string> out;
  std::stringstream stream(text);
  std::string item;
  while (std::getline(stream, item, ',')) {
    const auto begin = item.find_first_not_of(" \t");
    const auto end = item.find_last_not_of(" \t");
    if (begin != std::string::npos)
      out.push_back(item.substr(begin, end - begin + 1));
  }
  return out;
}

} // namespace

struct PhWebRtcInputResource::Impl {
  std::string streamName;
  int port = 8889;
  std::string iceServers;
  bool enabled = false;
  std::shared_ptr<PhWebRtcIngest> ingest;
};

PhWebRtcInputResource::PhWebRtcInputResource()
    : _impl(std::make_unique<Impl>()) {
  // Read as a media source (sound with the picture), not as a sensor.
  setServices(
      {std::make_shared<PhMediaService>([this] { return openSource(); })});
}

PhWebRtcInputResource::~PhWebRtcInputResource() {
  if (_impl->ingest)
    _impl->ingest->close();
}

void PhWebRtcInputResource::onEnable() {
  _impl->enabled = true;
  openSource();
  PhResource::onEnable();
}

void PhWebRtcInputResource::onDisable() {
  _impl->enabled = false;
  if (_impl->ingest)
    _impl->ingest->close();
  _impl->ingest.reset();
  PhResource::onDisable();
}

std::shared_ptr<PhMediaSource> PhWebRtcInputResource::openSource() {
  if (!_impl->ingest) {
    PhWebRtcIceSettings ice;
    ice.iceServers = splitList(_impl->iceServers);
    _impl->ingest = std::make_shared<PhWebRtcIngest>(
        getStreamName(), static_cast<uint16_t>(_impl->port), std::move(ice));
  }
  if (!_impl->ingest->isOpen())
    _impl->ingest->open();
  return _impl->ingest;
}

void PhWebRtcInputResource::setStreamName(const std::string &name) {
  if (_impl->streamName == name)
    return;
  _impl->streamName = name;
  // A new name is a new endpoint: the old one stops listening first.
  if (_impl->ingest) {
    _impl->ingest->close();
    _impl->ingest.reset();
    if (_impl->enabled)
      openSource();
  }
  notifyPropertyChanged("streamName");
}

std::string PhWebRtcInputResource::getStreamName() const {
  return _impl->streamName.empty() ? getName() : _impl->streamName;
}

void PhWebRtcInputResource::setPort(int port) {
  port = std::clamp(port, 1, 65535);
  if (_impl->port == port)
    return;
  _impl->port = port;
  if (_impl->ingest) {
    _impl->ingest->close();
    _impl->ingest.reset();
    if (_impl->enabled)
      openSource();
  }
  notifyPropertyChanged("port");
}

int PhWebRtcInputResource::getPort() const { return _impl->port; }

void PhWebRtcInputResource::setIceServers(const std::string &servers) {
  if (_impl->iceServers == servers)
    return;
  _impl->iceServers = servers;
  notifyPropertyChanged("iceServers");
}

std::string PhWebRtcInputResource::getIceServers() const {
  return _impl->iceServers;
}

std::string PhWebRtcInputResource::getUrl() const {
  return "http://localhost:" + std::to_string(_impl->port) +
         PhWebRtcServer::path(PhWebRtcServer::Kind::Whip, getStreamName());
}

bool PhWebRtcInputResource::isReceiving() const {
  return _impl->ingest && _impl->ingest->isReceiving();
}

uint64_t PhWebRtcInputResource::frameCount() const {
  return _impl->ingest ? _impl->ingest->frameCount() : 0;
}

PhVideoFrame PhWebRtcInputResource::acquireFrame() const {
  return _impl->ingest ? _impl->ingest->acquireFrame() : PhVideoFrame{};
}

int PhWebRtcInputResource::readAudio(float *out, int frames, int channels) {
  return _impl->ingest ? _impl->ingest->readAudio(out, frames, channels) : 0;
}

PH_REGISTRATION {
  PhType<PhWebRtcInputResource>("WebRtcInputResource")
      .module("WebRTC")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::AssetPreview, "media")
      .type_meta(PhMeta::AssetIcon, "broadcast")
      .type_meta(PhMeta::AssetColor, "#4fc1ff")
      .property("streamName", &PhWebRtcInputResource::getStreamName,
                &PhWebRtcInputResource::setStreamName)
      .property("port", &PhWebRtcInputResource::getPort,
                &PhWebRtcInputResource::setPort)
      .property("iceServers", &PhWebRtcInputResource::getIceServers,
                &PhWebRtcInputResource::setIceServers)
      .readonly_property("url", &PhWebRtcInputResource::getUrl);
}
