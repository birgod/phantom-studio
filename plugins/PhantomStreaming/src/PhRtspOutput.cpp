#include "PhRtspOutput.hpp"

#include <asset/PhAssetMeta.hpp>
#include <core/PhLog.hpp>
#include <reflection/PhReflection.hpp>
#include "PhRtspServer.hpp"

#include <algorithm>

PhRtspOutputTarget::PhRtspOutputTarget(std::string streamName, uint16_t port,
                                       PhCanvasEncoder::Settings settings)
    : PhEncodedOutputTarget(settings),
      _streamName(streamName.empty() ? "phantom" : std::move(streamName)),
      _port(port) {}

PhRtspOutputTarget::~PhRtspOutputTarget() { close(); }

bool PhRtspOutputTarget::openSink(std::string &error) {
  _server = PhRtspServer::acquire(_port, &error);
  if (!_server) {
    error = "cannot serve RTSP '" + _streamName + "': " + error;
    return false;
  }
  _stream = std::make_shared<PhRtspStream>([this] { requestKeyframe(); });
  _server->publish(_streamName, _stream);
  PH_LOG_INFO("PhantomStreaming: '{}' at rtsp://localhost:{}/{}", _streamName,
              _server->port(), _streamName);
  return true;
}

void PhRtspOutputTarget::closeSink() {
  if (_server && _stream)
    _server->unpublish(_streamName, _stream.get());
  _stream.reset();
  _server.reset();
}

std::string PhRtspOutputTarget::describe() const {
  std::string desc = "RTSP \"" + _streamName + "\"";
  if (_server && _stream) {
    desc += " — rtsp://localhost:" + std::to_string(_server->port()) + "/" +
            _streamName;
    const int playing = _stream->playing();
    desc += playing > 0 ? " — " + std::to_string(playing) + " playing"
                        : " — nobody playing";
  }
  return desc;
}

PhRtspOutputResource::PhRtspOutputResource() = default;
PhRtspOutputResource::~PhRtspOutputResource() = default;

std::unique_ptr<PhOutputTarget>
PhRtspOutputResource::createTarget(const PhOutputBinding &binding) {
  (void)binding;
  PhCanvasEncoder::Settings settings;
  settings.width = _resolution.x();
  settings.height = _resolution.y();
  settings.bitrate = _bitrateKbps * 1000;
  // Short GOPs: a client that connects waits for a keyframe (one is asked
  // for too, but not every encoder delivers it at once).
  settings.keyframeInterval = 1.0;
  settings.profile = PhMediaVideoProfile::H264Main;
  settings.bitstream = PhMediaBitstream::LengthPrefixed;
  settings.repeatParameterSets = false; // the stream adds them to each IDR
  return std::make_unique<PhRtspOutputTarget>(
      streamName(), static_cast<uint16_t>(_port), settings);
}

void PhRtspOutputResource::setStreamName(const std::string &name) {
  if (_streamName == name)
    return;
  _streamName = name;
  invalidateTarget();
}

std::string PhRtspOutputResource::streamName() const {
  return _streamName.empty() ? name() : _streamName;
}

void PhRtspOutputResource::setResolution(const PhVector2i &resolution) {
  if (_resolution == resolution)
    return;
  _resolution = resolution;
  invalidateTarget();
}

void PhRtspOutputResource::setBitrate(int kbps) {
  kbps = std::clamp(kbps, 100, 100000);
  if (_bitrateKbps == kbps)
    return;
  _bitrateKbps = kbps;
  invalidateTarget();
}

void PhRtspOutputResource::setPort(int port) {
  port = std::clamp(port, 1, 65535);
  if (_port == port)
    return;
  _port = port;
  invalidateTarget();
}

std::string PhRtspOutputResource::url() const {
  return "rtsp://localhost:" + std::to_string(_port) + "/" + streamName();
}

PH_REGISTRATION {
  PhType<PhRtspOutputResource>("RtspOutputResource")
      .module("Streaming")
      .constructor<>()
      .base_class<PhOutputResource>()
      .type_meta(PhMeta::AssetIcon, "broadcast")
      .type_meta(PhMeta::AssetColor, "#e5a50a")
      .property("streamName", &PhRtspOutputResource::streamName,
                &PhRtspOutputResource::setStreamName)
      .property("resolution", &PhRtspOutputResource::resolution,
                &PhRtspOutputResource::setResolution)
      .property("bitrate", &PhRtspOutputResource::bitrate,
                &PhRtspOutputResource::setBitrate)
      .property("port", &PhRtspOutputResource::port,
                &PhRtspOutputResource::setPort)
      .readonly_property("url", &PhRtspOutputResource::url);
}
