#include "PhAjaOutputResource.hpp"

#include <asset/PhAssetMeta.hpp>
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

  if (!optionListContains(outputDestinationOptions(), _outputDestination))
    _outputDestination = "Auto";
  if (!optionListContains(videoFormatOptions(), _videoFormat))
    _videoFormat = "Auto";
  if (!optionListContains(pixelFormatOptions(), _pixelFormat))
    _pixelFormat = "Auto";
  invalidateTarget();
  notifyPropertyChanged();
}

std::string PhAjaOutputResource::deviceOptions() const {
  return phAjaOutputDeviceOptions();
}

void PhAjaOutputResource::setOutputDestination(const std::string &destination) {
  const std::string value = destination.empty() ? "Auto" : destination;
  if (_outputDestination == value)
    return;
  _outputDestination = value;
  if (!optionListContains(pixelFormatOptions(), _pixelFormat))
    _pixelFormat = "Auto";
  invalidateTarget();
  notifyPropertyChanged();
}

std::string PhAjaOutputResource::outputDestinationOptions() const {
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

std::string PhAjaOutputResource::videoFormatOptions() const {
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

std::string PhAjaOutputResource::pixelFormatOptions() const {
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
      .method("deviceOptions", &PhAjaOutputResource::deviceOptions)
      .method("outputDestinationOptions",
              &PhAjaOutputResource::outputDestinationOptions)
      .method("videoFormatOptions", &PhAjaOutputResource::videoFormatOptions)
      .method("pixelFormatOptions", &PhAjaOutputResource::pixelFormatOptions)
      .property("deviceReference", &PhAjaOutputResource::deviceReference,
                &PhAjaOutputResource::setDeviceReference)
      .meta(PhMeta::OptionsMethod, "deviceOptions")
      .meta(PhMeta::Description,
            "AJA playback device. Auto uses this machine's output binding or "
            "the first available device.")
      .property("outputDestination", &PhAjaOutputResource::outputDestination,
                &PhAjaOutputResource::setOutputDestination)
      .meta(PhMeta::OptionsMethod, "outputDestinationOptions")
      .meta(PhMeta::Description,
            "Physical SDI or HDMI connector on the selected device.")
      .property("videoFormat", &PhAjaOutputResource::videoFormat,
                &PhAjaOutputResource::setVideoFormat)
      .meta(PhMeta::OptionsMethod, "videoFormatOptions")
      .meta(PhMeta::Description,
            "Signal mode supported by the selected AJA device. Its raster "
            "size defines the output resolution.")
      .property("pixelFormat", &PhAjaOutputResource::pixelFormat,
                &PhAjaOutputResource::setPixelFormat)
      .meta(PhMeta::OptionsMethod, "pixelFormatOptions")
      .meta(PhMeta::Description,
            "Frame-buffer pixel format supported by the selected device and "
            "output channel.")
      .property("outputFormat", &PhAjaOutputResource::outputFormat,
                &PhAjaOutputResource::setOutputFormat)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .property("channel", &PhAjaOutputResource::channel,
                &PhAjaOutputResource::setChannel)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, static_cast<int>(NTV2_MAX_NUM_CHANNELS) - 1);
}
