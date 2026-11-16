#include "PhDeckLinkOutputResource.hpp"

#include <reflection/PhReflection.hpp>
#include "PhDeckLinkApi.hpp"
#include "PhDeckLinkOutputTarget.hpp"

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

PhDeckLinkOutputResource::PhDeckLinkOutputResource() = default;
PhDeckLinkOutputResource::~PhDeckLinkOutputResource() = default;

std::unique_ptr<PhOutputTarget>
PhDeckLinkOutputResource::createTarget(const PhOutputBinding &binding) {
  const std::string &deviceName = _deviceName.empty() || _deviceName == "Auto"
                                      ? binding.deviceId
                                      : _deviceName;
  return std::make_unique<PhDeckLinkOutputTarget>(deviceName, _outputFormat,
                                                  _pixelFormat, _resolution.x(),
                                                  _resolution.y());
}

PhVector2i PhDeckLinkOutputResource::defaultResolution() const {
  PhDeckLinkOutputModeInfo mode;
  BMDPixelFormat pixelFormat = bmdFormatUnspecified;
  if (phDeckLinkResolveOutputMode(_deviceName, _outputFormat, _pixelFormat,
                                  _resolution.x(), _resolution.y(), mode,
                                  pixelFormat))
    return {mode.width, mode.height};
  return _resolution;
}

void PhDeckLinkOutputResource::setDeviceName(const std::string &name) {
  const std::string value = name.empty() ? "Auto" : name;
  if (_deviceName == value)
    return;
  _deviceName = value;
  if (!optionListContains(getOutputFormatOptions(), _outputFormat))
    _outputFormat = "Auto";
  if (!optionListContains(getPixelFormatOptions(), _pixelFormat))
    _pixelFormat = "Auto";
  invalidateTarget();
  notifyPropertyChanged();
}

std::string PhDeckLinkOutputResource::getDeviceOptions() const {
  return phDeckLinkOutputDeviceOptions();
}

void PhDeckLinkOutputResource::setOutputFormat(const std::string &format) {
  const std::string value = format.empty() ? "Auto" : format;
  if (_outputFormat == value)
    return;
  _outputFormat = value;
  if (!optionListContains(getPixelFormatOptions(), _pixelFormat))
    _pixelFormat = "Auto";
  invalidateTarget();
  notifyPropertyChanged();
}

std::string PhDeckLinkOutputResource::getOutputFormatOptions() const {
  return phDeckLinkOutputFormatOptions(_deviceName, _pixelFormat);
}

void PhDeckLinkOutputResource::setPixelFormat(const std::string &format) {
  const std::string value = format.empty() ? "Auto" : format;
  if (_pixelFormat == value)
    return;
  _pixelFormat = value;
  if (!optionListContains(getOutputFormatOptions(), _outputFormat))
    _outputFormat = "Auto";
  invalidateTarget();
  notifyPropertyChanged();
}

std::string PhDeckLinkOutputResource::getPixelFormatOptions() const {
  return phDeckLinkPixelFormatOptions(_deviceName, _outputFormat);
}

void PhDeckLinkOutputResource::setResolution(const PhVector2i &resolution) {
  if (_resolution == resolution)
    return;
  _resolution = resolution;
  invalidateTarget();
}

PH_REGISTRATION {
  PhType<PhDeckLinkOutputResource>("DeckLinkOutputResource")
      .module("DeckLink")
      .constructor<>()
      .base_class<PhOutputResource>()
      .type_meta(PhMeta::AssetIcon, "device-tv-old")
      .type_meta(PhMeta::AssetColor, "#e0a020")
      .method("getDeviceOptions", &PhDeckLinkOutputResource::getDeviceOptions)
      .method("getOutputFormatOptions",
              &PhDeckLinkOutputResource::getOutputFormatOptions)
      .method("getPixelFormatOptions",
              &PhDeckLinkOutputResource::getPixelFormatOptions)
      .property("deviceName", &PhDeckLinkOutputResource::getDeviceName,
                &PhDeckLinkOutputResource::setDeviceName)
      .meta("options_method", "getDeviceOptions")
      .meta(PhMeta::Description,
            "DeckLink playback device. Auto uses this machine's output "
            "binding or the first available device.")
      .property("outputFormat", &PhDeckLinkOutputResource::getOutputFormat,
                &PhDeckLinkOutputResource::setOutputFormat)
      .meta("options_method", "getOutputFormatOptions")
      .meta(PhMeta::Description,
            "Signal mode supported by the selected DeckLink device. The "
            "mode defines output resolution and frame rate.")
      .property("pixelFormat", &PhDeckLinkOutputResource::getPixelFormat,
                &PhDeckLinkOutputResource::setPixelFormat)
      .meta("options_method", "getPixelFormatOptions")
      .meta(PhMeta::Description,
            "Pixel layout supported by the selected signal mode. BGRA is "
            "the fastest direct path; YUV uses half the card-buffer bandwidth.")
      .property("resolution", &PhDeckLinkOutputResource::getResolution,
                &PhDeckLinkOutputResource::setResolution)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient, true);
}
