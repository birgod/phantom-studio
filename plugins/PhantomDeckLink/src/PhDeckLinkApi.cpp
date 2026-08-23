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
  return output.DoesSupportVideoMode(
             bmdVideoConnectionUnspecified, mode, format,
             bmdNoVideoOutputConversion, bmdSupportedVideoModeDefault, &actual,
             &supported) == S_OK &&
         supported;
}

bool modeSupports(const PhDeckLinkOutputModeInfo &mode,
                  BMDPixelFormat format) {
  switch (format) {
  case bmdFormat8BitBGRA:
    return mode.supportsBgra;
  case bmdFormat8BitYUV:
    return mode.supportsYuv8;
  case bmdFormatUnspecified:
    return mode.supportsBgra || mode.supportsYuv8;
  default:
    return false;
  }
}

std::string normalizedDeviceName(const std::string &name) {
  return name == "Auto" ? std::string() : name;
}

const PhDeckLinkOutputModeInfo *chooseAutomaticMode(
    const std::vector<PhDeckLinkOutputModeInfo> &modes,
    BMDPixelFormat pixelFormat, int preferredWidth, int preferredHeight) {
  const auto distanceFromPreferred = [&](const auto &mode) {
    const int64_t dx = mode.width >= preferredWidth
                           ? static_cast<int64_t>(mode.width) - preferredWidth
                           : static_cast<int64_t>(preferredWidth) - mode.width;
    const int64_t dy = mode.height >= preferredHeight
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
  return bmdFormatUnspecified;
}

std::string phDeckLinkPixelFormatToString(BMDPixelFormat format) {
  switch (format) {
  case bmdFormat8BitBGRA:
    return "8-bit BGRA";
  case bmdFormat8BitYUV:
    return "8-bit YUV 4:2:2";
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
        (info.supportsBgra || info.supportsYuv8))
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
  const BMDPixelFormat requested =
      phDeckLinkPixelFormatFromString(pixelFormat);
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
  for (const auto &mode : phDeckLinkOutputModes(deviceName)) {
    if (!outputFormat.empty() && outputFormat != "Auto" &&
        mode.name != outputFormat)
      continue;
    bgra = bgra || mode.supportsBgra;
    yuv8 = yuv8 || mode.supportsYuv8;
  }
  std::string options = "Auto";
  if (bgra)
    options = appendOption(std::move(options), "8-bit BGRA");
  if (yuv8)
    options = appendOption(std::move(options), "8-bit YUV 4:2:2");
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
    const auto found = std::find_if(modes.begin(), modes.end(), [&](const auto &m) {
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
    resolvedPixelFormat = mode->supportsBgra ? bmdFormat8BitBGRA
                                             : bmdFormat8BitYUV;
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

void *phDeckLinkOpen(REFIID interfaceId, const std::string &deviceName,
                     std::string *outResolvedName) {
  IDeckLinkIterator *iterator = makeIterator();
  if (!iterator)
    return nullptr;

  void *found = nullptr;
  IDeckLink *device = nullptr;
  while (!found && iterator->Next(&device) == S_OK) {
    const std::string name = phDeckLinkDisplayName(*device);
    if (deviceName.empty() || name == deviceName) {
      void *iface = nullptr;
      if (device->QueryInterface(interfaceId, &iface) == S_OK) {
        found = iface;
        if (outResolvedName)
          *outResolvedName = name;
      }
    }
    phDeckLinkRelease(device);
  }
  phDeckLinkRelease(iterator);
  return found;
}
