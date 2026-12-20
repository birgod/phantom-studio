#include "PhAjaInputResource.hpp"

#include <asset/PhAssetMeta.hpp>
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
  if (!optionListContains(inputSourceOptions(), _impl->inputSource))
    _impl->inputSource = "Auto";
  if (!optionListContains(videoFormatOptions(), _impl->videoFormat))
    _impl->videoFormat = "Auto";
  if (!optionListContains(pixelFormatOptions(), _impl->pixelFormat))
    _impl->pixelFormat = "Auto";
  _impl->reconnect();
  notifyPropertyChanged();
}

std::string PhAjaInputResource::deviceReference() const {
  return _impl->deviceReference;
}

std::string PhAjaInputResource::deviceOptions() const {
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

int PhAjaInputResource::channel() const { return _impl->channel; }

void PhAjaInputResource::setInputSource(const std::string &source) {
  const std::string value = source.empty() ? "Auto" : source;
  if (_impl->inputSource == value)
    return;
  _impl->inputSource = value;
  if (!optionListContains(pixelFormatOptions(), _impl->pixelFormat))
    _impl->pixelFormat = "Auto";
  _impl->reconnect();
  notifyPropertyChanged();
}

std::string PhAjaInputResource::inputSource() const {
  return _impl->inputSource;
}

std::string PhAjaInputResource::inputSourceOptions() const {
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

std::string PhAjaInputResource::videoFormat() const {
  return _impl->videoFormat;
}

std::string PhAjaInputResource::videoFormatOptions() const {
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

std::string PhAjaInputResource::pixelFormat() const {
  return _impl->pixelFormat;
}

std::string PhAjaInputResource::pixelFormatOptions() const {
  return phAjaInputPixelFormatOptions(_impl->deviceReference,
                                      _impl->inputSource, _impl->channel);
}

bool PhAjaInputResource::isCapturing() const {
  return _impl->capture && _impl->capture->isOpen();
}

std::string PhAjaInputResource::signal() const {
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
      .method("deviceOptions", &PhAjaInputResource::deviceOptions)
      .method("inputSourceOptions", &PhAjaInputResource::inputSourceOptions)
      .method("videoFormatOptions", &PhAjaInputResource::videoFormatOptions)
      .method("pixelFormatOptions", &PhAjaInputResource::pixelFormatOptions)
      .property("deviceReference", &PhAjaInputResource::deviceReference,
                &PhAjaInputResource::setDeviceReference)
      .meta(PhMeta::OptionsMethod, "deviceOptions")
      .property("inputSource", &PhAjaInputResource::inputSource,
                &PhAjaInputResource::setInputSource)
      .meta(PhMeta::OptionsMethod, "inputSourceOptions")
      .meta(PhMeta::Description,
            "Physical SDI or HDMI connector on the selected device.")
      .property("videoFormat", &PhAjaInputResource::videoFormat,
                &PhAjaInputResource::setVideoFormat)
      .meta(PhMeta::OptionsMethod, "videoFormatOptions")
      .meta(PhMeta::Description,
            "Expected input signal mode. Auto follows the format detected on "
            "the selected connector.")
      .property("pixelFormat", &PhAjaInputResource::pixelFormat,
                &PhAjaInputResource::setPixelFormat)
      .meta(PhMeta::OptionsMethod, "pixelFormatOptions")
      .meta(PhMeta::Description,
            "Frame-buffer pixel format used for capture and host transfer.")
      .property("channel", &PhAjaInputResource::channel,
                &PhAjaInputResource::setChannel)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, static_cast<int>(NTV2_MAX_NUM_CHANNELS) - 1);
}
