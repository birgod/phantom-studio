#include "PhAjaOutputResource.hpp"

#include <reflection/PhReflection.hpp>
#include "PhAjaApi.hpp"
#include "PhAjaOutputTarget.hpp"

#include <algorithm>

PhAjaOutputResource::PhAjaOutputResource() = default;
PhAjaOutputResource::~PhAjaOutputResource() = default;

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

PhVector2i PhAjaOutputResource::defaultResolution() const {
  const NTV2VideoFormat format = phAjaVideoFormatFromString(_videoFormat);
  if (NTV2_IS_VALID_VIDEO_FORMAT(format)) {
    const NTV2FormatDescriptor descriptor(format, NTV2_FBF_8BIT_YCBCR,
                                          NTV2_VANCMODE_OFF);
    if (descriptor.IsValid())
      return {static_cast<int>(descriptor.GetRasterWidth()),
              static_cast<int>(descriptor.GetRasterHeight(true))};
  }
  return {1920, 1080};
}

std::unique_ptr<PhOutputTarget>
PhAjaOutputResource::createTarget(const PhOutputBinding &binding) {
  const std::string &deviceReference =
      _deviceReference.empty() || _deviceReference == "Auto" ? binding.deviceId
                                                             : _deviceReference;
  return std::make_unique<PhAjaOutputTarget>(deviceReference, _channel,
                                             _outputDestination, _videoFormat,
                                             _pixelFormat);
}

void PhAjaOutputResource::setChannel(int channel) {
  channel = std::clamp(channel, 0, static_cast<int>(NTV2_MAX_NUM_CHANNELS) - 1);
  if (_channel == channel)
    return;
  _channel = channel;
  invalidateTarget();
}

void PhAjaOutputResource::setDeviceReference(const std::string &reference) {
  const std::string value = reference.empty() ? "Auto" : reference;
  if (_deviceReference == value)
    return;
  _deviceReference = value;

  if (!optionListContains(getOutputDestinationOptions(), _outputDestination))
    _outputDestination = "Auto";
  if (!optionListContains(getVideoFormatOptions(), _videoFormat))
    _videoFormat = "Auto";
  if (!optionListContains(getPixelFormatOptions(), _pixelFormat))
    _pixelFormat = "Auto";
  invalidateTarget();
  notifyPropertyChanged();
}

std::string PhAjaOutputResource::getDeviceOptions() const {
  return phAjaOutputDeviceOptions();
}

void PhAjaOutputResource::setOutputDestination(const std::string &destination) {
  const std::string value = destination.empty() ? "Auto" : destination;
  if (_outputDestination == value)
    return;
  _outputDestination = value;
  if (!optionListContains(getPixelFormatOptions(), _pixelFormat))
    _pixelFormat = "Auto";
  invalidateTarget();
  notifyPropertyChanged();
}

std::string PhAjaOutputResource::getOutputDestinationOptions() const {
  return phAjaOutputDestinationOptions(_deviceReference);
}

void PhAjaOutputResource::setVideoFormat(const std::string &format) {
  const std::string value = format.empty() ? "Auto" : format;
  if (_videoFormat == value)
    return;
  _videoFormat = value;
  invalidateTarget();
  notifyPropertyChanged();
}

std::string PhAjaOutputResource::getVideoFormatOptions() const {
  return phAjaVideoFormatOptions(_deviceReference);
}

void PhAjaOutputResource::setPixelFormat(const std::string &format) {
  const std::string value = format.empty() ? "Auto" : format;
  if (_pixelFormat == value)
    return;
  _pixelFormat = value;
  invalidateTarget();
  notifyPropertyChanged("pixelFormat");
}

std::string PhAjaOutputResource::getPixelFormatOptions() const {
  NTV2Channel channel = phAjaChannel(_channel);
  const NTV2OutputDestination destination =
      phAjaOutputDestinationFromString(_outputDestination);
  if (NTV2_IS_VALID_OUTPUT_DEST(destination))
    channel = NTV2OutputDestinationToChannel(destination);
  return phAjaPixelFormatOptions(_deviceReference, channel);
}

PH_REGISTRATION {
  PhType<PhAjaOutputResource>("AjaOutputResource")
      .module("AJANTV2")
      .constructor<>()
      .base_class<PhOutputResource>()
      .type_meta(PhMeta::AssetIcon, "device-tv-old")
      .type_meta(PhMeta::AssetColor, "#d52b1e")
      .method("getDeviceOptions", &PhAjaOutputResource::getDeviceOptions)
      .method("getOutputDestinationOptions",
              &PhAjaOutputResource::getOutputDestinationOptions)
      .method("getVideoFormatOptions",
              &PhAjaOutputResource::getVideoFormatOptions)
      .method("getPixelFormatOptions",
              &PhAjaOutputResource::getPixelFormatOptions)
      .property("deviceReference", &PhAjaOutputResource::getDeviceReference,
                &PhAjaOutputResource::setDeviceReference)
      .meta("options_method", "getDeviceOptions")
      .meta(PhMeta::Description,
            "AJA playback device. Auto uses this machine's output binding or "
            "the first available device.")
      .property("outputDestination", &PhAjaOutputResource::getOutputDestination,
                &PhAjaOutputResource::setOutputDestination)
      .meta("options_method", "getOutputDestinationOptions")
      .meta(PhMeta::Description,
            "Physical SDI or HDMI connector on the selected device.")
      .property("videoFormat", &PhAjaOutputResource::getVideoFormat,
                &PhAjaOutputResource::setVideoFormat)
      .meta("options_method", "getVideoFormatOptions")
      .meta(PhMeta::Description,
            "Signal mode supported by the selected AJA device. Its raster "
            "size defines the output resolution.")
      .property("pixelFormat", &PhAjaOutputResource::getPixelFormat,
                &PhAjaOutputResource::setPixelFormat)
      .meta("options_method", "getPixelFormatOptions")
      .meta(PhMeta::Description,
            "Frame-buffer pixel format supported by the selected device and "
            "output channel.")
      .property("outputFormat", &PhAjaOutputResource::getOutputFormat,
                &PhAjaOutputResource::setOutputFormat)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient, true)
      .property("channel", &PhAjaOutputResource::getChannel,
                &PhAjaOutputResource::setChannel)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, static_cast<int>(NTV2_MAX_NUM_CHANNELS) - 1);
}
