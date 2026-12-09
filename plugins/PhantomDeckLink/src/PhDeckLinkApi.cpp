#include "PhDeckLinkApi.hpp"

#include <algorithm>
#include <sstream>

namespace {

// The iterator is the entry point the dispatch source provides; it returns null
// when the driver is not installed, which is how a machine with no Desktop
// Video says so.
#ifdef _WIN32
struct ComApartment {
  ComApartment() : result(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
  ~ComApartment() {
    if (result == S_OK || result == S_FALSE)
      CoUninitialize();
  }

  HRESULT result;
};

IDeckLinkIterator *makeIterator() {
  // Hold COM initialized for as long as this thread can use DeckLink objects.
  // RPC_E_CHANGED_MODE means the host already initialized another apartment;
  // CoCreateInstance is valid in that existing apartment.
  thread_local ComApartment apartment;
  if (FAILED(apartment.result) && apartment.result != RPC_E_CHANGED_MODE)
    return nullptr;

  IDeckLinkIterator *iterator = nullptr;
  if (CoCreateInstance(CLSID_CDeckLinkIterator, nullptr, CLSCTX_ALL,
                       IID_IDeckLinkIterator,
                       reinterpret_cast<void **>(&iterator)) != S_OK)
    return nullptr;
  return iterator;
}

using NativeDeckLinkString = BSTR;

std::string toUtf8(NativeDeckLinkString value) {
  if (!value)
    return {};
  const int wideLength = static_cast<int>(SysStringLen(value));
  const int length = WideCharToMultiByte(CP_UTF8, 0, value, wideLength, nullptr,
                                         0, nullptr, nullptr);
  std::string result(static_cast<size_t>(length), '\0');
  if (length > 0)
    WideCharToMultiByte(CP_UTF8, 0, value, wideLength, result.data(), length,
                        nullptr, nullptr);
  return result;
}

void freeDeckLinkString(NativeDeckLinkString value) { SysFreeString(value); }
#elif defined(__APPLE__)
IDeckLinkIterator *makeIterator() { return CreateDeckLinkIteratorInstance(); }

using NativeDeckLinkString = CFStringRef;

std::string toUtf8(NativeDeckLinkString value) {
  if (!value)
    return {};
  const CFIndex length = CFStringGetLength(value);
  const CFIndex capacity =
      CFStringGetMaximumSizeForEncoding(length, kCFStringEncodingUTF8) + 1;
  std::string result(static_cast<size_t>(capacity), '\0');
  if (!CFStringGetCString(value, result.data(), capacity,
                          kCFStringEncodingUTF8))
    return {};
  result.resize(std::char_traits<char>::length(result.c_str()));
  return result;
}

void freeDeckLinkString(NativeDeckLinkString value) {
  if (value)
    CFRelease(value);
}
#else
IDeckLinkIterator *makeIterator() { return CreateDeckLinkIteratorInstance(); }

using NativeDeckLinkString = const char *;

std::string toUtf8(NativeDeckLinkString value) {
  return value ? std::string(value) : std::string();
}

void freeDeckLinkString(NativeDeckLinkString value) {
  free(const_cast<char *>(value));
}
#endif

template <typename Getter> std::string deckLinkString(Getter &&getter) {
  NativeDeckLinkString name = nullptr;
  if (getter(&name) != S_OK || !name)
    return {};
  std::string result = toUtf8(name);
  freeDeckLinkString(name);
  return result;
}

bool supportsPixelFormat(IDeckLinkOutput &output, BMDDisplayMode mode,
                         BMDPixelFormat format) {
  BMDDisplayMode actual = bmdModeUnknown;
  PhDeckLinkBool supported = false;
  return output.DoesSupportVideoMode(bmdVideoConnectionUnspecified, mode,
                                     format, bmdNoVideoOutputConversion,
                                     bmdSupportedVideoModeDefault, &actual,
                                     &supported) == S_OK &&
         supported;
}

bool supportsPixelFormat(IDeckLinkInput &input, BMDVideoConnection connection,
                         BMDDisplayMode mode, BMDPixelFormat format) {
  BMDDisplayMode actual = bmdModeUnknown;
  PhDeckLinkBool supported = false;
  return input.DoesSupportVideoMode(
             connection, mode, format, bmdNoVideoInputConversion,
             bmdSupportedVideoModeDefault, &actual, &supported) == S_OK &&
         supported;
}

const PhDeckLinkInputConnectionInfo kInputConnections[] = {
    {"SDI", bmdVideoConnectionSDI},
    {"HDMI", bmdVideoConnectionHDMI},
    {"Optical SDI", bmdVideoConnectionOpticalSDI},
    {"Component", bmdVideoConnectionComponent},
    {"Composite", bmdVideoConnectionComposite},
    {"S-Video", bmdVideoConnectionSVideo},
    {"Ethernet", bmdVideoConnectionEthernet},
    {"Optical Ethernet", bmdVideoConnectionOpticalEthernet},
    {"Internal", bmdVideoConnectionInternal},
};

bool modeSupports(const PhDeckLinkOutputModeInfo &mode, BMDPixelFormat format) {
  switch (format) {
  case bmdFormat8BitBGRA:
    return mode.supportsBgra;
  case bmdFormat8BitYUV:
    return mode.supportsYuv8;
  case bmdFormat10BitYUV:
    return mode.supportsYuv10;
  case bmdFormatUnspecified:
    return mode.supportsBgra || mode.supportsYuv8;
  default:
    return false;
  }
}

bool modeSupports(const PhDeckLinkInputModeInfo &mode, BMDPixelFormat format) {
  switch (format) {
  case bmdFormat8BitBGRA:
    return mode.supportsBgra;
  case bmdFormat8BitYUV:
    return mode.supportsYuv8;
  case bmdFormat8BitARGB:
    return mode.supportsRgb8;
  case bmdFormat10BitRGB:
    return mode.supportsRgb10;
  case bmdFormat10BitYUV:
    return mode.supportsYuv10;
  case bmdFormatUnspecified:
    return mode.supportsBgra || mode.supportsYuv8 || mode.supportsRgb8 ||
           mode.supportsRgb10 || mode.supportsYuv10;
  default:
    return false;
  }
}

std::string normalizedDeviceName(const std::string &name) {
  return name == "Auto" ? std::string() : name;
}

const PhDeckLinkOutputModeInfo *
chooseAutomaticMode(const std::vector<PhDeckLinkOutputModeInfo> &modes,
                    BMDPixelFormat pixelFormat, int preferredWidth,
                    int preferredHeight) {
  const auto distanceFromPreferred = [&](const auto &mode) {
    const int64_t dx = mode.width >= preferredWidth
                           ? static_cast<int64_t>(mode.width) - preferredWidth
                           : static_cast<int64_t>(preferredWidth) - mode.width;
    const int64_t dy =
        mode.height >= preferredHeight
            ? static_cast<int64_t>(mode.height) - preferredHeight
            : static_cast<int64_t>(preferredHeight) - mode.height;
    return dx + dy;
  };
  const auto isFaster = [](const auto &left, const auto &right) {
    return left.timeScale * right.frameDuration >
           right.timeScale * left.frameDuration;
  };

  const PhDeckLinkOutputModeInfo *best = nullptr;
  for (const auto &mode : modes) {
    if (!modeSupports(mode, pixelFormat))
      continue;
    if (!best || distanceFromPreferred(mode) < distanceFromPreferred(*best) ||
        (distanceFromPreferred(mode) == distanceFromPreferred(*best) &&
         isFaster(mode, *best)))
      best = &mode;
  }
  return best;
}

std::string appendOption(std::string options, const std::string &option) {
  if (option.empty())
    return options;
  if (!options.empty())
    options += '\n';
  options += option;
  return options;
}

} // namespace

std::string phDeckLinkDisplayName(IDeckLink &device) {
  return deckLinkString(
      [&](NativeDeckLinkString *name) { return device.GetDisplayName(name); });
}

std::string phDeckLinkModeName(IDeckLinkDisplayMode &mode) {
  return deckLinkString(
      [&](NativeDeckLinkString *name) { return mode.GetName(name); });
}

std::string phDeckLinkOutputDeviceOptions() {
  std::string options = "Auto";
  for (const auto &device : phDeckLinkDevices())
    options = appendOption(std::move(options), device.name);
  return options;
}

BMDPixelFormat phDeckLinkPixelFormatFromString(const std::string &name) {
  if (name == "8-bit BGRA")
    return bmdFormat8BitBGRA;
  if (name == "8-bit YUV 4:2:2" || name == "8-bit YUV")
    return bmdFormat8BitYUV;
  if (name == "8-bit RGB 4:4:4" || name == "8-bit RGB" || name == "8-bit ARGB")
    return bmdFormat8BitARGB;
  if (name == "10-bit RGB 4:4:4" || name == "10-bit RGB" ||
      name == "10-bit RGB (r210)")
    return bmdFormat10BitRGB;
  if (name == "10-bit YUV 4:2:2" || name == "10-bit YUV")
    return bmdFormat10BitYUV;
  return bmdFormatUnspecified;
}

std::string phDeckLinkPixelFormatToString(BMDPixelFormat format) {
  switch (format) {
  case bmdFormat8BitBGRA:
    return "8-bit BGRA";
  case bmdFormat8BitYUV:
    return "8-bit YUV 4:2:2";
  case bmdFormat8BitARGB:
    return "8-bit RGB 4:4:4";
  case bmdFormat10BitRGB:
    return "10-bit RGB 4:4:4";
  case bmdFormat10BitYUV:
    return "10-bit YUV 4:2:2";
  default:
    return "Auto";
  }
}

std::vector<PhDeckLinkOutputModeInfo>
phDeckLinkOutputModes(IDeckLinkOutput &output) {
  std::vector<PhDeckLinkOutputModeInfo> modes;
  IDeckLinkDisplayModeIterator *iterator = nullptr;
  if (output.GetDisplayModeIterator(&iterator) != S_OK || !iterator)
    return modes;

  IDeckLinkDisplayMode *displayMode = nullptr;
  while (iterator->Next(&displayMode) == S_OK) {
    PhDeckLinkOutputModeInfo info;
    info.name = phDeckLinkModeName(*displayMode);
    info.mode = displayMode->GetDisplayMode();
    info.width = static_cast<int>(displayMode->GetWidth());
    info.height = static_cast<int>(displayMode->GetHeight());
    displayMode->GetFrameRate(&info.frameDuration, &info.timeScale);
    info.supportsBgra =
        supportsPixelFormat(output, info.mode, bmdFormat8BitBGRA);
    info.supportsYuv8 =
        supportsPixelFormat(output, info.mode, bmdFormat8BitYUV);
    info.supportsYuv10 =
        supportsPixelFormat(output, info.mode, bmdFormat10BitYUV);
    if (info.name.empty()) {
      std::ostringstream generated;
      generated << info.width << 'x' << info.height;
      if (info.frameDuration > 0)
        generated << " @ "
                  << static_cast<double>(info.timeScale) /
                         static_cast<double>(info.frameDuration)
                  << " fps";
      info.name = generated.str();
    }
    if (info.mode != bmdModeUnknown && info.width > 0 && info.height > 0 &&
        info.frameDuration > 0 && info.timeScale > 0 &&
        (info.supportsBgra || info.supportsYuv8 || info.supportsYuv10))
      modes.push_back(std::move(info));
    phDeckLinkRelease(displayMode);
  }
  phDeckLinkRelease(iterator);
  return modes;
}

std::vector<PhDeckLinkOutputModeInfo>
phDeckLinkOutputModes(const std::string &deviceName) {
  IDeckLinkOutput *output =
      phDeckLinkOpenOutput(normalizedDeviceName(deviceName));
  if (!output)
    return {};
  auto modes = phDeckLinkOutputModes(*output);
  phDeckLinkRelease(output);
  return modes;
}

std::string phDeckLinkOutputFormatOptions(const std::string &deviceName,
                                          const std::string &pixelFormat) {
  const BMDPixelFormat requested = phDeckLinkPixelFormatFromString(pixelFormat);
  std::string options = "Auto";
  for (const auto &mode : phDeckLinkOutputModes(deviceName))
    if (modeSupports(mode, requested))
      options = appendOption(std::move(options), mode.name);
  return options;
}

std::string phDeckLinkPixelFormatOptions(const std::string &deviceName,
                                         const std::string &outputFormat) {
  bool bgra = false;
  bool yuv8 = false;
  bool yuv10 = false;
  for (const auto &mode : phDeckLinkOutputModes(deviceName)) {
    if (!outputFormat.empty() && outputFormat != "Auto" &&
        mode.name != outputFormat)
      continue;
    bgra = bgra || mode.supportsBgra;
    yuv8 = yuv8 || mode.supportsYuv8;
    yuv10 = yuv10 || mode.supportsYuv10;
  }
  std::string options = "Auto";
  if (bgra)
    options = appendOption(std::move(options), "8-bit BGRA");
  if (yuv8)
    options = appendOption(std::move(options), "8-bit YUV 4:2:2");
  if (yuv10)
    options = appendOption(std::move(options), "10-bit YUV 4:2:2");
  return options;
}

bool phDeckLinkResolveOutputMode(IDeckLinkOutput &output,
                                 const std::string &outputFormat,
                                 const std::string &pixelFormat,
                                 int preferredWidth, int preferredHeight,
                                 PhDeckLinkOutputModeInfo &resolvedMode,
                                 BMDPixelFormat &resolvedPixelFormat) {
  const auto modes = phDeckLinkOutputModes(output);
  const BMDPixelFormat requestedPixel =
      phDeckLinkPixelFormatFromString(pixelFormat);
  const PhDeckLinkOutputModeInfo *mode = nullptr;
  if (!outputFormat.empty() && outputFormat != "Auto") {
    const auto found =
        std::find_if(modes.begin(), modes.end(), [&](const auto &m) {
          return m.name == outputFormat && modeSupports(m, requestedPixel);
        });
    if (found != modes.end())
      mode = &*found;
  } else {
    mode = chooseAutomaticMode(modes, requestedPixel, preferredWidth,
                               preferredHeight);
  }
  if (!mode)
    return false;

  resolvedPixelFormat = requestedPixel;
  if (resolvedPixelFormat == bmdFormatUnspecified)
    resolvedPixelFormat =
        mode->supportsBgra ? bmdFormat8BitBGRA : bmdFormat8BitYUV;
  if (!modeSupports(*mode, resolvedPixelFormat))
    return false;
  resolvedMode = *mode;
  return true;
}

bool phDeckLinkResolveOutputMode(const std::string &deviceName,
                                 const std::string &outputFormat,
                                 const std::string &pixelFormat,
                                 int preferredWidth, int preferredHeight,
                                 PhDeckLinkOutputModeInfo &resolvedMode,
                                 BMDPixelFormat &resolvedPixelFormat) {
  IDeckLinkOutput *output =
      phDeckLinkOpenOutput(normalizedDeviceName(deviceName));
  if (!output)
    return false;
  const bool resolved = phDeckLinkResolveOutputMode(
      *output, outputFormat, pixelFormat, preferredWidth, preferredHeight,
      resolvedMode, resolvedPixelFormat);
  phDeckLinkRelease(output);
  return resolved;
}

std::string phDeckLinkInputDeviceOptions() {
  std::string options = "Auto";
  for (const auto &device : phDeckLinkDevices(IID_IDeckLinkInput))
    options = appendOption(std::move(options), device.name);
  return options;
}

BMDVideoConnection
phDeckLinkInputConnectionFromString(const std::string &name) {
  const auto found =
      std::find_if(std::begin(kInputConnections), std::end(kInputConnections),
                   [&](const auto &entry) { return entry.name == name; });
  return found == std::end(kInputConnections) ? bmdVideoConnectionUnspecified
                                              : found->connection;
}

std::string phDeckLinkInputConnectionToString(BMDVideoConnection connection) {
  const auto found = std::find_if(
      std::begin(kInputConnections), std::end(kInputConnections),
      [&](const auto &entry) { return entry.connection == connection; });
  return found == std::end(kInputConnections) ? "Auto" : found->name;
}

std::vector<PhDeckLinkInputConnectionInfo>
phDeckLinkInputConnections(const std::string &deviceName) {
  auto *input = static_cast<IDeckLinkInput *>(
      phDeckLinkOpen(IID_IDeckLinkInput, normalizedDeviceName(deviceName)));
  if (!input)
    return {};

  int64_t available = 0;
  IDeckLinkProfileAttributes *attributes = nullptr;
  if (input->QueryInterface(IID_IDeckLinkProfileAttributes,
                            reinterpret_cast<void **>(&attributes)) == S_OK &&
      attributes) {
    attributes->GetInt(BMDDeckLinkVideoInputConnections, &available);
    phDeckLinkRelease(attributes);
  }
  phDeckLinkRelease(input);

  std::vector<PhDeckLinkInputConnectionInfo> connections;
  for (const auto &entry : kInputConnections)
    if ((static_cast<BMDVideoConnection>(available) & entry.connection) != 0)
      connections.push_back(entry);
  return connections;
}

std::string phDeckLinkInputConnectionOptions(const std::string &deviceName) {
  std::string options = "Auto";
  for (const auto &connection : phDeckLinkInputConnections(deviceName))
    options = appendOption(std::move(options), connection.name);
  return options;
}

std::vector<PhDeckLinkInputModeInfo>
phDeckLinkInputModes(IDeckLinkInput &input, BMDVideoConnection connection) {
  std::vector<PhDeckLinkInputModeInfo> modes;
  IDeckLinkDisplayModeIterator *iterator = nullptr;
  if (input.GetDisplayModeIterator(&iterator) != S_OK || !iterator)
    return modes;

  IDeckLinkDisplayMode *displayMode = nullptr;
  while (iterator->Next(&displayMode) == S_OK) {
    PhDeckLinkInputModeInfo info;
    info.name = phDeckLinkModeName(*displayMode);
    info.mode = displayMode->GetDisplayMode();
    info.width = static_cast<int>(displayMode->GetWidth());
    info.height = static_cast<int>(displayMode->GetHeight());
    displayMode->GetFrameRate(&info.frameDuration, &info.timeScale);
    info.supportsBgra =
        supportsPixelFormat(input, connection, info.mode, bmdFormat8BitBGRA);
    info.supportsYuv8 =
        supportsPixelFormat(input, connection, info.mode, bmdFormat8BitYUV);
    info.supportsRgb8 =
        supportsPixelFormat(input, connection, info.mode, bmdFormat8BitARGB);
    info.supportsRgb10 =
        supportsPixelFormat(input, connection, info.mode, bmdFormat10BitRGB);
    info.supportsYuv10 =
        supportsPixelFormat(input, connection, info.mode, bmdFormat10BitYUV);
    if (info.name.empty()) {
      std::ostringstream generated;
      generated << info.width << 'x' << info.height;
      if (info.frameDuration > 0)
        generated << " @ "
                  << static_cast<double>(info.timeScale) /
                         static_cast<double>(info.frameDuration)
                  << " fps";
      info.name = generated.str();
    }
    if (info.mode != bmdModeUnknown && info.width > 0 && info.height > 0 &&
        info.frameDuration > 0 && info.timeScale > 0 &&
        (info.supportsBgra || info.supportsYuv8 || info.supportsRgb8 ||
         info.supportsRgb10 || info.supportsYuv10))
      modes.push_back(std::move(info));
    phDeckLinkRelease(displayMode);
  }
  phDeckLinkRelease(iterator);
  return modes;
}

std::vector<PhDeckLinkInputModeInfo>
phDeckLinkInputModes(const std::string &deviceName,
                     const std::string &inputConnection) {
  auto *input = static_cast<IDeckLinkInput *>(
      phDeckLinkOpen(IID_IDeckLinkInput, normalizedDeviceName(deviceName)));
  if (!input)
    return {};
  auto modes = phDeckLinkInputModes(
      *input, phDeckLinkInputConnectionFromString(inputConnection));
  phDeckLinkRelease(input);
  return modes;
}

std::string phDeckLinkInputFormatOptions(const std::string &deviceName,
                                         const std::string &pixelFormat,
                                         const std::string &inputConnection) {
  const BMDPixelFormat requested = phDeckLinkPixelFormatFromString(pixelFormat);
  std::string options = "Auto";
  for (const auto &mode : phDeckLinkInputModes(deviceName, inputConnection))
    if (modeSupports(mode, requested))
      options = appendOption(std::move(options), mode.name);
  return options;
}

std::string
phDeckLinkInputPixelFormatOptions(const std::string &deviceName,
                                  const std::string &inputFormat,
                                  const std::string &inputConnection) {
  bool bgra = false;
  bool yuv8 = false;
  bool rgb8 = false;
  bool rgb10 = false;
  bool yuv10 = false;
  for (const auto &mode : phDeckLinkInputModes(deviceName, inputConnection)) {
    if (!inputFormat.empty() && inputFormat != "Auto" &&
        mode.name != inputFormat)
      continue;
    bgra = bgra || mode.supportsBgra;
    yuv8 = yuv8 || mode.supportsYuv8;
    rgb8 = rgb8 || mode.supportsRgb8;
    rgb10 = rgb10 || mode.supportsRgb10;
    yuv10 = yuv10 || mode.supportsYuv10;
  }
  std::string options = "Auto";
  if (bgra)
    options = appendOption(std::move(options), "8-bit BGRA");
  if (yuv8)
    options = appendOption(std::move(options), "8-bit YUV 4:2:2");
  if (rgb8)
    options = appendOption(std::move(options), "8-bit RGB 4:4:4");
  if (rgb10)
    options = appendOption(std::move(options), "10-bit RGB 4:4:4");
  if (yuv10)
    options = appendOption(std::move(options), "10-bit YUV 4:2:2");
  return options;
}

bool phDeckLinkResolveInputMode(IDeckLinkInput &input,
                                BMDVideoConnection inputConnection,
                                const std::string &inputFormat,
                                const std::string &pixelFormat,
                                BMDDisplayMode preferredMode,
                                PhDeckLinkInputModeInfo &resolvedMode,
                                BMDPixelFormat &resolvedPixelFormat) {
  const auto modes = phDeckLinkInputModes(input, inputConnection);
  const BMDPixelFormat requestedPixel =
      phDeckLinkPixelFormatFromString(pixelFormat);
  const PhDeckLinkInputModeInfo *mode = nullptr;
  if (!inputFormat.empty() && inputFormat != "Auto") {
    const auto found =
        std::find_if(modes.begin(), modes.end(), [&](const auto &m) {
          return m.name == inputFormat && modeSupports(m, requestedPixel);
        });
    if (found != modes.end())
      mode = &*found;
  } else {
    const auto preferred =
        std::find_if(modes.begin(), modes.end(), [&](const auto &m) {
          return m.mode == preferredMode && modeSupports(m, requestedPixel);
        });
    if (preferred != modes.end())
      mode = &*preferred;
    if (!mode) {
      const auto first =
          std::find_if(modes.begin(), modes.end(), [&](const auto &m) {
            return modeSupports(m, requestedPixel);
          });
      if (first != modes.end())
        mode = &*first;
    }
  }
  if (!mode)
    return false;

  resolvedPixelFormat = requestedPixel;
  if (resolvedPixelFormat == bmdFormatUnspecified) {
    if (mode->supportsBgra)
      resolvedPixelFormat = bmdFormat8BitBGRA;
    else if (mode->supportsYuv8)
      resolvedPixelFormat = bmdFormat8BitYUV;
    else if (mode->supportsRgb8)
      resolvedPixelFormat = bmdFormat8BitARGB;
    else if (mode->supportsRgb10)
      resolvedPixelFormat = bmdFormat10BitRGB;
    else
      resolvedPixelFormat = bmdFormat10BitYUV;
  }
  if (!modeSupports(*mode, resolvedPixelFormat))
    return false;
  resolvedMode = *mode;
  return true;
}

PhDeckLinkHdrMetadata phDeckLinkHdrMetadata(const PhColorSpace &signal,
                                            const PhHdrMetadata &metadata) {
  PhDeckLinkHdrMetadata result;
  result.ints = {{bmdDeckLinkFrameMetadataColorspace,
                  signal.primaries == PhColorPrimaries::BT2020
                      ? bmdColorspaceRec2020
                      : bmdColorspaceRec709},
                 {bmdDeckLinkFrameMetadataHDRElectroOpticalTransferFunc,
                  signal.transfer == PhColorTransfer::Hlg ? 3 : 2}};
  const auto primaries = phHdrMasteringPrimaries(metadata.masteringDisplay);
  result.floats = {
      {bmdDeckLinkFrameMetadataHDRDisplayPrimariesRedX, primaries.red.x},
      {bmdDeckLinkFrameMetadataHDRDisplayPrimariesRedY, primaries.red.y},
      {bmdDeckLinkFrameMetadataHDRDisplayPrimariesGreenX, primaries.green.x},
      {bmdDeckLinkFrameMetadataHDRDisplayPrimariesGreenY, primaries.green.y},
      {bmdDeckLinkFrameMetadataHDRDisplayPrimariesBlueX, primaries.blue.x},
      {bmdDeckLinkFrameMetadataHDRDisplayPrimariesBlueY, primaries.blue.y},
      {bmdDeckLinkFrameMetadataHDRWhitePointX, primaries.white.x},
      {bmdDeckLinkFrameMetadataHDRWhitePointY, primaries.white.y},
      {bmdDeckLinkFrameMetadataHDRMaxDisplayMasteringLuminance,
       metadata.maxMasteringLuminance},
      {bmdDeckLinkFrameMetadataHDRMinDisplayMasteringLuminance,
       metadata.minMasteringLuminance},
      {bmdDeckLinkFrameMetadataHDRMaximumContentLightLevel,
       metadata.maxContentLightLevel},
      {bmdDeckLinkFrameMetadataHDRMaximumFrameAverageLightLevel,
       metadata.maxFrameAverageLightLevel}};
  return result;
}

bool phDeckLinkStampHdrMetadata(IDeckLinkMutableVideoFrame &frame,
                                const PhDeckLinkHdrMetadata &metadata) {
  IDeckLinkVideoFrameMutableMetadataExtensions *extensions = nullptr;
  if (frame.QueryInterface(IID_IDeckLinkVideoFrameMutableMetadataExtensions,
                           reinterpret_cast<void **>(&extensions)) != S_OK ||
      !extensions)
    return false;
  bool ok = true;
  for (const auto &[id, value] : metadata.ints)
    ok = extensions->SetInt(id, value) == S_OK && ok;
  for (const auto &[id, value] : metadata.floats)
    ok = extensions->SetFloat(id, value) == S_OK && ok;
  phDeckLinkRelease(extensions);
  if (ok)
    frame.SetFlags(frame.GetFlags() | bmdFrameContainsHDRMetadata);
  return ok;
}

std::vector<PhDeckLinkDeviceInfo> phDeckLinkDevices(REFIID interfaceId) {
  std::vector<PhDeckLinkDeviceInfo> devices;
  IDeckLinkIterator *iterator = makeIterator();
  if (!iterator)
    return devices;

  IDeckLink *device = nullptr;
  while (iterator->Next(&device) == S_OK) {
    IUnknown *iface = nullptr;
    if (device->QueryInterface(interfaceId,
                               reinterpret_cast<void **>(&iface)) == S_OK) {
      devices.push_back({phDeckLinkDisplayName(*device)});
      phDeckLinkRelease(iface);
    }
    phDeckLinkRelease(device);
  }
  phDeckLinkRelease(iterator);
  return devices;
}

IDeckLink *phDeckLinkOpenDevice(REFIID interfaceId,
                                const std::string &deviceName,
                                std::string *outResolvedName) {
  IDeckLinkIterator *iterator = makeIterator();
  if (!iterator)
    return nullptr;

  IDeckLink *found = nullptr;
  IDeckLink *device = nullptr;
  while (!found && iterator->Next(&device) == S_OK) {
    const std::string name = phDeckLinkDisplayName(*device);
    if (deviceName.empty() || name == deviceName) {
      void *iface = nullptr;
      if (device->QueryInterface(interfaceId, &iface) == S_OK && iface) {
        reinterpret_cast<IUnknown *>(iface)->Release();
        found = device;
        device = nullptr;
        if (outResolvedName)
          *outResolvedName = name;
      }
    }
    phDeckLinkRelease(device);
  }
  phDeckLinkRelease(iterator);
  return found;
}

void *phDeckLinkOpen(REFIID interfaceId, const std::string &deviceName,
                     std::string *outResolvedName) {
  IDeckLink *device =
      phDeckLinkOpenDevice(interfaceId, deviceName, outResolvedName);
  if (!device)
    return nullptr;
  void *iface = nullptr;
  device->QueryInterface(interfaceId, &iface);
  phDeckLinkRelease(device);
  return iface;
}
