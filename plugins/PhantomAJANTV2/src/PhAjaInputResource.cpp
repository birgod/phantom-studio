#include "PhAjaInputResource.hpp"

#include <media/PhMediaService.hpp>
#include <reflection/PhReflection.hpp>
#include "PhAjaCapture.hpp"
#include "PhAjaCaptures.hpp"

#include <algorithm>
#include <chrono>

struct PhAjaInputResource::Impl {
  std::string deviceReference;
  int channel = 0;
  std::string inputSource = "Auto";
  std::string videoFormat = "Auto";
  std::string pixelFormat = "Auto";
  std::shared_ptr<PhAjaCapture> capture;
  std::chrono::steady_clock::time_point nextAttempt{};

  void connect() {
    const auto now = std::chrono::steady_clock::now();
    if (now < nextAttempt)
      return;
    nextAttempt = now + std::chrono::milliseconds(500);
    capture = PhAjaCaptures::acquire(deviceReference, channel, inputSource,
                                     videoFormat, pixelFormat);
  }

  void disconnect() {
    capture.reset();
    nextAttempt = {};
    PhAjaCaptures::collect();
  }

  void reconnect() {
    if (!capture)
      return;
    disconnect();
    connect();
  }
};

namespace {

bool optionListContains(const std::string &options, const std::string &value) {
  if (value.empty())
    return false;
  size_t begin = 0;
  while (begin <= options.size()) {
    const size_t end = options.find('\n', begin);
    if (options.substr(begin, end - begin) == value)
      return true;
    if (end == std::string::npos)
      break;
    begin = end + 1;
  }
  return false;
}

} // namespace

PhAjaInputResource::PhAjaInputResource() : _impl(std::make_unique<Impl>()) {
  // Read as a media source (sound and timecode with the picture), not as a
  // sensor.
  setServices(
      {std::make_shared<PhMediaService>([this] { return openSource(); })});
}

PhAjaInputResource::~PhAjaInputResource() = default;

void PhAjaInputResource::setDeviceReference(const std::string &reference) {
  if (_impl->deviceReference == reference)
    return;
  _impl->deviceReference = reference;
  if (!optionListContains(getInputSourceOptions(), _impl->inputSource))
    _impl->inputSource = "Auto";
  if (!optionListContains(getVideoFormatOptions(), _impl->videoFormat))
    _impl->videoFormat = "Auto";
  if (!optionListContains(getPixelFormatOptions(), _impl->pixelFormat))
    _impl->pixelFormat = "Auto";
  _impl->reconnect();
  notifyPropertyChanged();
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
  _impl->reconnect();
  notifyPropertyChanged();
}

int PhAjaInputResource::getChannel() const { return _impl->channel; }

void PhAjaInputResource::setInputSource(const std::string &source) {
  const std::string value = source.empty() ? "Auto" : source;
  if (_impl->inputSource == value)
    return;
  _impl->inputSource = value;
  if (!optionListContains(getPixelFormatOptions(), _impl->pixelFormat))
    _impl->pixelFormat = "Auto";
  _impl->reconnect();
  notifyPropertyChanged();
}

std::string PhAjaInputResource::getInputSource() const {
  return _impl->inputSource;
}

std::string PhAjaInputResource::getInputSourceOptions() const {
  return phAjaInputSourceOptions(_impl->deviceReference);
}

void PhAjaInputResource::setVideoFormat(const std::string &format) {
  const std::string value = format.empty() ? "Auto" : format;
  if (_impl->videoFormat == value)
    return;
  _impl->videoFormat = value;
  _impl->reconnect();
  notifyPropertyChanged("videoFormat");
}

std::string PhAjaInputResource::getVideoFormat() const {
  return _impl->videoFormat;
}

std::string PhAjaInputResource::getVideoFormatOptions() const {
  return phAjaInputVideoFormatOptions(_impl->deviceReference);
}

void PhAjaInputResource::setPixelFormat(const std::string &format) {
  const std::string value = format.empty() ? "Auto" : format;
  if (_impl->pixelFormat == value)
    return;
  _impl->pixelFormat = value;
  _impl->reconnect();
  notifyPropertyChanged("pixelFormat");
}

std::string PhAjaInputResource::getPixelFormat() const {
  return _impl->pixelFormat;
}

std::string PhAjaInputResource::getPixelFormatOptions() const {
  return phAjaInputPixelFormatOptions(_impl->deviceReference,
                                      _impl->inputSource, _impl->channel);
}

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
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::AssetPreview, "media")
      .type_meta(PhMeta::AssetIcon, "player-play")
      .type_meta(PhMeta::AssetColor, "#d52b1e")
      .method("getDeviceListStr", &PhAjaInputResource::getDeviceListStr)
      .method("getInputSourceOptions",
              &PhAjaInputResource::getInputSourceOptions)
      .method("getVideoFormatOptions",
              &PhAjaInputResource::getVideoFormatOptions)
      .method("getPixelFormatOptions",
              &PhAjaInputResource::getPixelFormatOptions)
      .property("deviceReference", &PhAjaInputResource::getDeviceReference,
                &PhAjaInputResource::setDeviceReference)
      .meta("options_method", "getDeviceListStr")
      .property("inputSource", &PhAjaInputResource::getInputSource,
                &PhAjaInputResource::setInputSource)
      .meta("options_method", "getInputSourceOptions")
      .meta(PhMeta::Description,
            "Physical SDI or HDMI connector on the selected device.")
      .property("videoFormat", &PhAjaInputResource::getVideoFormat,
                &PhAjaInputResource::setVideoFormat)
      .meta("options_method", "getVideoFormatOptions")
      .meta(PhMeta::Description,
            "Expected input signal mode. Auto follows the format detected on "
            "the selected connector.")
      .property("pixelFormat", &PhAjaInputResource::getPixelFormat,
                &PhAjaInputResource::setPixelFormat)
      .meta("options_method", "getPixelFormatOptions")
      .meta(PhMeta::Description,
            "Frame-buffer pixel format used for capture and host transfer.")
      .property("channel", &PhAjaInputResource::getChannel,
                &PhAjaInputResource::setChannel)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, static_cast<int>(NTV2_MAX_NUM_CHANNELS) - 1);
}
