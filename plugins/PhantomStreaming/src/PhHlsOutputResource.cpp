#include "PhHlsOutputResource.hpp"

#include "PhHlsOutputTarget.hpp"
#include "PhHlsServer.hpp"

#include <reflection/PhReflection.hpp>

#include <algorithm>

PhHlsOutputResource::PhHlsOutputResource() = default;
PhHlsOutputResource::~PhHlsOutputResource() = default;

std::unique_ptr<PhOutputTarget>
PhHlsOutputResource::createTarget(const PhOutputBinding &binding) {
  (void)binding; // a stream is named, not placed on a screen
  PhHlsEncoder::Settings encoder;
  encoder.width = _resolution.x();
  encoder.height = _resolution.y();
  encoder.bitrate = _bitrateKbps * 1000;
  encoder.segmentDuration = _segmentDuration;
  PhHlsStream::Settings stream;
  stream.segmentDuration = _segmentDuration;
  stream.partDuration = _partDuration;
  return std::make_unique<PhHlsOutputTarget>(getStreamName(), static_cast<uint16_t>(_port),
                                             encoder, stream);
}

void PhHlsOutputResource::setStreamName(const std::string &name) {
  if (_streamName == name)
    return;
  _streamName = name;
  invalidateTarget();
}

std::string PhHlsOutputResource::getStreamName() const {
  return _streamName.empty() ? getName() : _streamName;
}

void PhHlsOutputResource::setResolution(const PhVector2i &resolution) {
  if (_resolution == resolution)
    return;
  _resolution = resolution;
  invalidateTarget();
}

void PhHlsOutputResource::setBitrate(int kbps) {
  kbps = std::clamp(kbps, 100, 100000);
  if (_bitrateKbps == kbps)
    return;
  _bitrateKbps = kbps;
  invalidateTarget();
}

void PhHlsOutputResource::setPort(int port) {
  port = std::clamp(port, 1, 65535);
  if (_port == port)
    return;
  _port = port;
  invalidateTarget();
}

void PhHlsOutputResource::setSegmentDuration(double seconds) {
  seconds = std::clamp(seconds, 0.5, 10.0);
  if (_segmentDuration == seconds)
    return;
  _segmentDuration = seconds;
  _partDuration = std::min(_partDuration, seconds);
  invalidateTarget();
}

void PhHlsOutputResource::setPartDuration(double seconds) {
  seconds = std::clamp(seconds, 0.1, _segmentDuration);
  if (_partDuration == seconds)
    return;
  _partDuration = seconds;
  invalidateTarget();
}

std::string PhHlsOutputResource::getUrl() const {
  return "http://localhost:" + std::to_string(_port) + PhHlsServer::path(getStreamName()) +
         "index.m3u8";
}

PH_REGISTRATION {
  PhType<PhHlsOutputResource>("HlsOutputResource")
      .module("Streaming")
      .constructor<>()
      .base_class<PhOutputResource>()
      .type_meta(PhMeta::AssetIcon, "broadcast")
      .type_meta(PhMeta::AssetColor, "#e5a50a")
      .property("streamName", &PhHlsOutputResource::getStreamName,
                &PhHlsOutputResource::setStreamName)
      .property("resolution", &PhHlsOutputResource::getResolution,
                &PhHlsOutputResource::setResolution)
      .property("bitrate", &PhHlsOutputResource::getBitrate,
                &PhHlsOutputResource::setBitrate)
      .property("port", &PhHlsOutputResource::getPort, &PhHlsOutputResource::setPort)
      .property("segmentDuration", &PhHlsOutputResource::getSegmentDuration,
                &PhHlsOutputResource::setSegmentDuration)
      .property("partDuration", &PhHlsOutputResource::getPartDuration,
                &PhHlsOutputResource::setPartDuration)
      .readonly_property("url", &PhHlsOutputResource::getUrl);
}
