#include "PhDeckLinkInputResource.hpp"

#include <core/PhImage.hpp>
#include <media/PhMediaService.hpp>
#include <reflection/PhReflection.hpp>
#include "PhDeckLinkCapture.hpp"
#include "PhDeckLinkCaptures.hpp"

#include <chrono>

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

struct PhDeckLinkInputResource::Impl {
  // The setting lives here rather than in the capture: the capture is shared
  // and only exists while this resource is enabled, but a card can be chosen
  // (and saved) long before anything opens it.
  std::string deviceName = "Auto";
  std::string inputConnection = "Auto";
  std::string inputFormat = "Auto";
  std::string pixelFormat = "Auto";
  std::shared_ptr<PhDeckLinkCapture> capture;
  // A card that was busy or absent may be free later, so opening is retried --
  // but not on every frame.
  std::chrono::steady_clock::time_point nextAttempt{};

  void connect() {
    const auto now = std::chrono::steady_clock::now();
    if (now < nextAttempt)
      return;
    nextAttempt = now + std::chrono::milliseconds(500);
    capture = PhDeckLinkCaptures::acquire(deviceName, inputFormat, pixelFormat,
                                          inputConnection);
  }

  void disconnect() {
    capture.reset();
    nextAttempt = {};
    PhDeckLinkCaptures::collect();
  }
};

PhDeckLinkInputResource::PhDeckLinkInputResource()
    : _impl(std::make_unique<Impl>()) {
  // Read as a media source (sound and timecode with the picture), not as a
  // sensor.
  setServices(
      {std::make_shared<PhMediaService>([this] { return openSource(); })});
}

PhDeckLinkInputResource::~PhDeckLinkInputResource() = default;

void PhDeckLinkInputResource::setDeviceName(const std::string &name) {
  const std::string value = name.empty() ? "Auto" : name;
  if (_impl->deviceName == value)
    return;
  _impl->deviceName = value;
  if (!optionListContains(inputConnectionOptions(), _impl->inputConnection))
    _impl->inputConnection = "Auto";
  if (!optionListContains(inputFormatOptions(), _impl->inputFormat))
    _impl->inputFormat = "Auto";
  if (!optionListContains(pixelFormatOptions(), _impl->pixelFormat))
    _impl->pixelFormat = "Auto";
  // Let the old card go before asking for the new one: a capture device is
  // exclusive, so holding both would fail on a machine with one card.
  if (_impl->capture) {
    _impl->disconnect();
    _impl->connect();
  }
  notifyPropertyChanged();
}

std::string PhDeckLinkInputResource::deviceName() const {
  return _impl->deviceName;
}

std::string PhDeckLinkInputResource::deviceListStr() const {
  return deviceOptions();
}

std::string PhDeckLinkInputResource::deviceOptions() const {
  return phDeckLinkInputDeviceOptions();
}

void PhDeckLinkInputResource::setInputConnection(
    const std::string &connection) {
  const std::string value = connection.empty() ? "Auto" : connection;
  if (_impl->inputConnection == value)
    return;
  _impl->inputConnection = value;
  if (!optionListContains(inputFormatOptions(), _impl->inputFormat))
    _impl->inputFormat = "Auto";
  if (!optionListContains(pixelFormatOptions(), _impl->pixelFormat))
    _impl->pixelFormat = "Auto";
  if (_impl->capture) {
    _impl->disconnect();
    _impl->connect();
  }
  notifyPropertyChanged();
}

std::string PhDeckLinkInputResource::inputConnection() const {
  return _impl->inputConnection;
}

std::string PhDeckLinkInputResource::inputConnectionOptions() const {
  return phDeckLinkInputConnectionOptions(_impl->deviceName);
}

void PhDeckLinkInputResource::setInputFormat(const std::string &format) {
  const std::string value = format.empty() ? "Auto" : format;
  if (_impl->inputFormat == value)
    return;
  _impl->inputFormat = value;
  if (!optionListContains(pixelFormatOptions(), _impl->pixelFormat))
    _impl->pixelFormat = "Auto";
  if (_impl->capture) {
    _impl->disconnect();
    _impl->connect();
  }
  notifyPropertyChanged();
}

std::string PhDeckLinkInputResource::inputFormat() const {
  return _impl->inputFormat;
}

std::string PhDeckLinkInputResource::inputFormatOptions() const {
  return phDeckLinkInputFormatOptions(_impl->deviceName, _impl->pixelFormat,
                                      _impl->inputConnection);
}

void PhDeckLinkInputResource::setPixelFormat(const std::string &format) {
  const std::string value = format.empty() ? "Auto" : format;
  if (_impl->pixelFormat == value)
    return;
  _impl->pixelFormat = value;
  if (!optionListContains(inputFormatOptions(), _impl->inputFormat))
    _impl->inputFormat = "Auto";
  if (_impl->capture) {
    _impl->disconnect();
    _impl->connect();
  }
  notifyPropertyChanged();
}

std::string PhDeckLinkInputResource::pixelFormat() const {
  return _impl->pixelFormat;
}

std::string PhDeckLinkInputResource::pixelFormatOptions() const {
  return phDeckLinkInputPixelFormatOptions(
      _impl->deviceName, _impl->inputFormat, _impl->inputConnection);
}

bool PhDeckLinkInputResource::isCapturing() const {
  return _impl->capture && _impl->capture->isCapturing();
}

std::string PhDeckLinkInputResource::signal() const {
  return _impl->capture ? _impl->capture->describeSignal() : std::string();
}

uint64_t PhDeckLinkInputResource::frameCount() const {
  return _impl->capture ? _impl->capture->frameCount() : 0;
}

PhVideoFrame PhDeckLinkInputResource::acquireFrame() const {
  if (!_impl->capture)
    _impl->connect();
  return _impl->capture ? _impl->capture->acquireFrame() : PhVideoFrame{};
}

std::shared_ptr<PhMediaSource> PhDeckLinkInputResource::openSource() {
  // A failed reconnect leaves the resource without a capture. MediaPlayer asks
  // live resources for their source every update, so retry here just like NDI
  // and AJA do instead of leaving its texture permanently empty.
  if (!_impl->capture)
    _impl->connect();
  return _impl->capture;
}

int PhDeckLinkInputResource::readAudio(float *out, int frames, int channels) {
  return _impl->capture ? _impl->capture->readAudio(out, frames, channels) : 0;
}

void PhDeckLinkInputResource::onEnable() {
  _impl->connect();
  PhResource::onEnable();
}

void PhDeckLinkInputResource::onDisable() {
  _impl->disconnect();
  PhResource::onDisable();
}

PH_REGISTRATION {
  PhType<PhDeckLinkInputResource>("DeckLinkInputResource")
      .module("DeckLink")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::AssetPreview, "media")
      .type_meta(PhMeta::AssetIcon, "player-play")
      .type_meta(PhMeta::AssetColor, "#ff9d5c")
      .method("deviceOptions", &PhDeckLinkInputResource::deviceOptions)
      .method("deviceListStr", &PhDeckLinkInputResource::deviceListStr)
      .method("inputConnectionOptions",
              &PhDeckLinkInputResource::inputConnectionOptions)
      .method("inputFormatOptions",
              &PhDeckLinkInputResource::inputFormatOptions)
      .method("pixelFormatOptions",
              &PhDeckLinkInputResource::pixelFormatOptions)
      .property("deviceName", &PhDeckLinkInputResource::deviceName,
                &PhDeckLinkInputResource::setDeviceName)
      .meta("options_method", "deviceOptions")
      .meta(PhMeta::Description,
            "DeckLink capture device. Auto uses the first available input.")
      .property("inputConnection", &PhDeckLinkInputResource::inputConnection,
                &PhDeckLinkInputResource::setInputConnection)
      .meta("options_method", "inputConnectionOptions")
      .meta(PhMeta::Description,
            "Physical video input connector. Select HDMI, SDI, or the actual "
            "connector carrying the signal.")
      .property("inputFormat", &PhDeckLinkInputResource::inputFormat,
                &PhDeckLinkInputResource::setInputFormat)
      .meta("options_method", "inputFormatOptions")
      .meta(PhMeta::Description,
            "Input signal mode. Auto follows format changes when supported by "
            "the selected DeckLink device.")
      .property("pixelFormat", &PhDeckLinkInputResource::pixelFormat,
                &PhDeckLinkInputResource::setPixelFormat)
      .meta("options_method", "pixelFormatOptions")
      .meta(PhMeta::Description,
            "Capture pixel layout supported by the selected input mode. YUV "
            "is converted to the engine's BGRA format using SIMD.");
}
