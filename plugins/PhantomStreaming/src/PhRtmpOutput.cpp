#include "PhRtmpOutput.hpp"

#include <asset/PhAssetMeta.hpp>
#include <core/PhLog.hpp>
#include <reflection/PhReflection.hpp>

#include <algorithm>

PhRtmpOutputTarget::PhRtmpOutputTarget(PhRtmpPublisher::Destination destination,
                                       PhCanvasEncoder::Settings settings)
    : PhEncodedOutputTarget(settings), _destination(std::move(destination)) {}

PhRtmpOutputTarget::~PhRtmpOutputTarget() { close(); }

bool PhRtmpOutputTarget::openSink(std::string &error) {
  (void)error;
  // Connecting happens on the publisher's thread: an unreachable server is
  // retried there, not a reason to keep the output closed.
  _publisher = std::make_unique<PhRtmpPublisher>(_destination,
                                                 [this] { requestKeyframe(); });
  _publisher->start();
  return true;
}

void PhRtmpOutputTarget::closeSink() {
  if (_publisher)
    _publisher->stop();
  _publisher.reset();
}

std::string PhRtmpOutputTarget::describe() const {
  // The key stays out of what is shown.
  std::string desc = "RTMP " + _destination.tcUrl;
  if (_publisher)
    desc += " — " + _publisher->status();
  return desc;
}

PhRtmpOutputResource::PhRtmpOutputResource() = default;
PhRtmpOutputResource::~PhRtmpOutputResource() = default;

std::unique_ptr<PhOutputTarget>
PhRtmpOutputResource::createTarget(const PhOutputBinding &binding) {
  (void)binding;
  PhRtmpPublisher::Destination destination;
  std::string error;
  if (!PhRtmpPublisher::parse(_url, _streamKey, destination, error)) {
    PH_LOG_ERROR("PhantomStreaming: RTMP output '{}': {}", name(), error);
    return nullptr;
  }
  PhCanvasEncoder::Settings settings;
  settings.width = _resolution.x();
  settings.height = _resolution.y();
  settings.bitrate = _bitrateKbps * 1000;
  settings.keyframeInterval = _keyframeInterval;
  settings.profile = PhMediaVideoProfile::H264High;
  settings.bitstream = PhMediaBitstream::LengthPrefixed; // FLV carries AVCC
  settings.repeatParameterSets = false;
  return std::make_unique<PhRtmpOutputTarget>(std::move(destination), settings);
}

void PhRtmpOutputResource::setUrl(const std::string &url) {
  if (_url == url)
    return;
  _url = url;
  invalidateTarget();
}

void PhRtmpOutputResource::setStreamKey(const std::string &key) {
  if (_streamKey == key)
    return;
  _streamKey = key;
  invalidateTarget();
}

void PhRtmpOutputResource::setResolution(const PhVector2i &resolution) {
  if (_resolution == resolution)
    return;
  _resolution = resolution;
  invalidateTarget();
}

void PhRtmpOutputResource::setBitrate(int kbps) {
  kbps = std::clamp(kbps, 100, 100000);
  if (_bitrateKbps == kbps)
    return;
  _bitrateKbps = kbps;
  invalidateTarget();
}

void PhRtmpOutputResource::setKeyframeInterval(double seconds) {
  seconds = std::clamp(seconds, 0.5, 10.0);
  if (_keyframeInterval == seconds)
    return;
  _keyframeInterval = seconds;
  invalidateTarget();
}

PH_REGISTRATION {
  PhType<PhRtmpOutputResource>("RtmpOutputResource")
      .module("Streaming")
      .constructor<>()
      .base_class<PhOutputResource>()
      .type_meta(PhMeta::AssetIcon, "broadcast")
      .type_meta(PhMeta::AssetColor, "#e5a50a")
      .property("url", &PhRtmpOutputResource::url,
                &PhRtmpOutputResource::setUrl)
      .property("streamKey", &PhRtmpOutputResource::streamKey,
                &PhRtmpOutputResource::setStreamKey)
      .property("resolution", &PhRtmpOutputResource::resolution,
                &PhRtmpOutputResource::setResolution)
      .property("bitrate", &PhRtmpOutputResource::bitrate,
                &PhRtmpOutputResource::setBitrate)
      .property("keyframeInterval", &PhRtmpOutputResource::keyframeInterval,
                &PhRtmpOutputResource::setKeyframeInterval);
}
