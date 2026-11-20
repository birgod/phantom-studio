#include "PhWebRtcOutputResource.hpp"

#include "PhWebRtcOutputTarget.hpp"
#include "PhWebRtcServer.hpp"

#include <reflection/PhReflection.hpp>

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

PhWebRtcOutputResource::PhWebRtcOutputResource() = default;
PhWebRtcOutputResource::~PhWebRtcOutputResource() = default;

std::unique_ptr<PhOutputTarget>
PhWebRtcOutputResource::createTarget(const PhOutputBinding &binding) {
  (void)binding; // a stream is named, not placed on a screen
  PhWebRtcBroadcast::Settings settings;
  settings.width = _resolution.x();
  settings.height = _resolution.y();
  settings.bitrate = _bitrateKbps * 1000;
  settings.minBitrate = std::min(settings.bitrate, 300000);
  settings.ice.iceServers = splitList(_iceServers);
  return std::make_unique<PhWebRtcOutputTarget>(
      getStreamName(), static_cast<uint16_t>(_port), std::move(settings));
}

void PhWebRtcOutputResource::setStreamName(const std::string &name) {
  if (_streamName == name)
    return;
  _streamName = name;
  invalidateTarget();
}

std::string PhWebRtcOutputResource::getStreamName() const {
  return _streamName.empty() ? getName() : _streamName;
}

void PhWebRtcOutputResource::setResolution(const PhVector2i &resolution) {
  if (_resolution == resolution)
    return;
  _resolution = resolution;
  invalidateTarget();
}

void PhWebRtcOutputResource::setBitrate(int kbps) {
  kbps = std::clamp(kbps, 100, 100000);
  if (_bitrateKbps == kbps)
    return;
  _bitrateKbps = kbps;
  invalidateTarget();
}

void PhWebRtcOutputResource::setPort(int port) {
  port = std::clamp(port, 1, 65535);
  if (_port == port)
    return;
  _port = port;
  invalidateTarget();
}

void PhWebRtcOutputResource::setIceServers(const std::string &servers) {
  if (_iceServers == servers)
    return;
  _iceServers = servers;
  invalidateTarget();
}

std::string PhWebRtcOutputResource::getUrl() const {
  return "http://localhost:" + std::to_string(_port) +
         PhWebRtcServer::path(PhWebRtcServer::Kind::Whep, getStreamName());
}

PH_REGISTRATION {
  PhType<PhWebRtcOutputResource>("WebRtcOutputResource")
      .module("WebRTC")
      .constructor<>()
      .base_class<PhOutputResource>()
      .type_meta(PhMeta::AssetIcon, "broadcast")
      .type_meta(PhMeta::AssetColor, "#4fc1ff")
      .property("streamName", &PhWebRtcOutputResource::getStreamName,
                &PhWebRtcOutputResource::setStreamName)
      .property("resolution", &PhWebRtcOutputResource::getResolution,
                &PhWebRtcOutputResource::setResolution)
      .property("bitrate", &PhWebRtcOutputResource::getBitrate,
                &PhWebRtcOutputResource::setBitrate)
      .property("port", &PhWebRtcOutputResource::getPort,
                &PhWebRtcOutputResource::setPort)
      .property("iceServers", &PhWebRtcOutputResource::getIceServers,
                &PhWebRtcOutputResource::setIceServers)
      .readonly_property("url", &PhWebRtcOutputResource::getUrl);
}
