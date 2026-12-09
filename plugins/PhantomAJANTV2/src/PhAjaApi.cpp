#include "PhAjaApi.hpp"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <unordered_map>

#include <ajabase/system/process.h>
#include <ntv2debug.h>
#include <ntv2vpid.h>

namespace {

struct DeviceLease {
  int references = 0;
  NTV2TaskMode savedTaskMode = NTV2_DISABLE_TASKS;
};

std::mutex deviceLeasesMutex;
std::unordered_map<std::string, DeviceLease> deviceLeases;

std::string outputDeviceReference(const std::string &deviceReference) {
  if (!deviceReference.empty() && deviceReference != "Auto")
    return deviceReference;
  const auto devices = phAjaOutputDevices();
  return devices.empty() ? std::string() : devices.front().reference;
}

std::string inputDeviceReference(const std::string &deviceReference) {
  if (!deviceReference.empty() && deviceReference != "Auto")
    return deviceReference;
  const auto devices = phAjaDevices();
  const auto found =
      std::find_if(devices.begin(), devices.end(), [](const auto &device) {
        return device.canCapture && device.inputCount > 0;
      });
  return found == devices.end() ? std::string() : found->reference;
}

bool inputSourceIsSupported(NTV2InputSource source,
                            const NTV2InputSourceSet &sources) {
  return NTV2_IS_VALID_INPUT_SOURCE(source) &&
         (NTV2_INPUT_SOURCE_IS_SDI(source) ||
          NTV2_INPUT_SOURCE_IS_HDMI(source)) &&
         sources.contains(source);
}

} // namespace

std::vector<PhAjaDeviceInfo> phAjaDevices() {
  std::vector<PhAjaDeviceInfo> result;
  for (ULWord index = 0;; ++index) {
    CNTV2Card card;
    if (!CNTV2DeviceScanner::GetDeviceAtIndex(index, card))
      break;

    PhAjaDeviceInfo info;
    info.reference = CNTV2DeviceScanner::GetDeviceRefName(card);
    info.displayName = card.GetDisplayName();
    info.modelName = card.GetModelName();
    info.inputCount = static_cast<int>(card.features().GetNumVideoInputs());
    info.outputCount = static_cast<int>(card.features().GetNumVideoOutputs());
    info.canCapture = card.features().CanDoCapture();
    info.canPlayback = card.features().CanDoPlayback();
    result.push_back(std::move(info));
  }
  return result;
}

std::vector<PhAjaDeviceInfo> phAjaOutputDevices() {
  auto devices = phAjaDevices();
  std::erase_if(devices, [](const PhAjaDeviceInfo &device) {
    return !device.canPlayback;
  });
  return devices;
}

bool phAjaOpen(const std::string &deviceReference, CNTV2Card &card,
               std::string *resolvedReference) {
  const bool opened = deviceReference.empty()
                          ? CNTV2DeviceScanner::GetDeviceAtIndex(0, card)
                          : CNTV2DeviceScanner::GetFirstDeviceFromArgument(
                                deviceReference, card);
  if (!opened || !card.IsOpen() || !card.IsDeviceReady()) {
    card.Close();
    return false;
  }
  if (resolvedReference)
    *resolvedReference = CNTV2DeviceScanner::GetDeviceRefName(card);
  return true;
}

NTV2Channel phAjaChannel(int channel) {
  if (channel < 0 || channel >= static_cast<int>(NTV2_MAX_NUM_CHANNELS))
    return NTV2_CHANNEL1;
  return static_cast<NTV2Channel>(channel);
}

ULWord phAjaAppSignature() { return NTV2_FOURCC('P', 'A', 'J', 'A'); }

int32_t phAjaProcessId() { return static_cast<int32_t>(AJAProcess::GetPid()); }

bool phAjaAcquire(CNTV2Card &card) {
  if (!card.IsOpen())
    return false;
  const std::string reference = CNTV2DeviceScanner::GetDeviceRefName(card);
  std::lock_guard lock(deviceLeasesMutex);

  auto found = deviceLeases.find(reference);
  NTV2TaskMode savedTaskMode = NTV2_DISABLE_TASKS;
  if (found == deviceLeases.end())
    card.GetTaskMode(savedTaskMode);
  if (!card.AcquireStreamForApplicationWithReference(phAjaAppSignature(),
                                                     phAjaProcessId()))
    return false;

  if (found == deviceLeases.end()) {
    card.SetTaskMode(NTV2_OEM_TASKS);
    deviceLeases.emplace(reference, DeviceLease{1, savedTaskMode});
  } else {
    ++found->second.references;
  }
  return true;
}

void phAjaRelease(CNTV2Card &card) {
  if (!card.IsOpen())
    return;
  const std::string reference = CNTV2DeviceScanner::GetDeviceRefName(card);
  std::lock_guard lock(deviceLeasesMutex);

  const auto found = deviceLeases.find(reference);
  if (found != deviceLeases.end() && found->second.references == 1) {
    card.SetTaskMode(found->second.savedTaskMode);
    deviceLeases.erase(found);
  } else if (found != deviceLeases.end()) {
    --found->second.references;
  }
  card.ReleaseStreamForApplicationWithReference(phAjaAppSignature(),
                                                phAjaProcessId());
}

NTV2VideoFormat phAjaChooseVideoFormat(CNTV2Card &card, int width, int height) {
  NTV2VideoFormatSet formats;
  NTV2DeviceGetSupportedVideoFormats(card.GetDeviceID(), formats);

  NTV2VideoFormat best = NTV2_FORMAT_UNKNOWN;
  double bestRate = 0.0;
  for (const NTV2VideoFormat format : formats) {
    const NTV2FormatDescriptor descriptor(format, NTV2_FBF_8BIT_YCBCR,
                                          NTV2_VANCMODE_OFF);
    if (!descriptor.IsValid() ||
        static_cast<int>(descriptor.GetRasterWidth()) != width ||
        static_cast<int>(descriptor.GetRasterHeight(true)) != height)
      continue;
    const double rate =
        GetFramesPerSecond(GetNTV2FrameRateFromVideoFormat(format));
    if (rate > bestRate) {
      best = format;
      bestRate = rate;
    }
  }
  return best;
}

std::string phAjaOutputDeviceOptions() {
  std::string result = "Auto";
  for (const auto &device : phAjaOutputDevices())
    result += "\n" + device.reference;
  return result;
}

std::string phAjaVideoFormatOptions(const std::string &deviceReference) {
  std::string result = "Auto";
  CNTV2Card card;
  const std::string reference = outputDeviceReference(deviceReference);
  if (!phAjaOpen(reference, card))
    return result;

  NTV2VideoFormatSet formats;
  NTV2DeviceGetSupportedVideoFormats(card.GetDeviceID(), formats);
  for (const NTV2VideoFormat format : formats) {
    const std::string name = phAjaVideoFormatToString(format);
    if (!name.empty())
      result += "\n" + name;
  }
  return result;
}

std::string phAjaVideoFormatToString(NTV2VideoFormat format) {
  if (!NTV2_IS_VALID_VIDEO_FORMAT(format))
    return {};
  const std::string display = NTV2VideoFormatToString(format, true);
  const std::string key = NTV2VideoFormatString(format);
  if (display.empty())
    return key;
  if (key.empty())
    return display;
  return display + " [" + key + "]";
}

NTV2VideoFormat phAjaVideoFormatFromString(const std::string &name) {
  if (name.empty() || name == "Auto")
    return NTV2_FORMAT_UNKNOWN;
  for (int value = 0; value < static_cast<int>(NTV2_MAX_NUM_VIDEO_FORMATS);
       ++value) {
    const auto format = static_cast<NTV2VideoFormat>(value);
    if (NTV2_IS_VALID_VIDEO_FORMAT(format) &&
        (phAjaVideoFormatToString(format) == name ||
         NTV2VideoFormatToString(format, true) == name))
      return format;
  }
  return NTV2_FORMAT_UNKNOWN;
}

std::string phAjaInputSourceToString(NTV2InputSource source) {
  if (!NTV2_IS_VALID_INPUT_SOURCE(source) ||
      (!NTV2_INPUT_SOURCE_IS_SDI(source) && !NTV2_INPUT_SOURCE_IS_HDMI(source)))
    return {};
  return NTV2InputSourceToString(source, true);
}

NTV2InputSource phAjaInputSourceFromString(const std::string &name) {
  if (name.empty() || name == "Auto")
    return NTV2_INPUTSOURCE_INVALID;
  for (int value = 0; value < static_cast<int>(NTV2_NUM_INPUTSOURCES);
       ++value) {
    const auto source = static_cast<NTV2InputSource>(value);
    if (phAjaInputSourceToString(source) == name)
      return source;
  }
  return NTV2_INPUTSOURCE_INVALID;
}

std::string phAjaInputSourceOptions(const std::string &deviceReference) {
  std::string result = "Auto";
  CNTV2Card card;
  if (!phAjaOpen(inputDeviceReference(deviceReference), card))
    return result;

  NTV2InputSourceSet sources;
  NTV2DeviceGetSupportedInputSources(card.GetDeviceID(), sources,
                                     NTV2_IOKINDS_ALL);
  for (const NTV2InputSource source : sources) {
    const std::string name = phAjaInputSourceToString(source);
    if (!name.empty())
      result += "\n" + name;
  }
  return result;
}

std::string phAjaInputVideoFormatOptions(const std::string &deviceReference) {
  std::string result = "Auto";
  CNTV2Card card;
  if (!phAjaOpen(inputDeviceReference(deviceReference), card))
    return result;

  NTV2VideoFormatSet formats;
  NTV2DeviceGetSupportedVideoFormats(card.GetDeviceID(), formats);
  for (const NTV2VideoFormat format : formats) {
    const std::string name = phAjaVideoFormatToString(format);
    if (!name.empty())
      result += "\n" + name;
  }
  return result;
}

std::string phAjaInputPixelFormatOptions(const std::string &deviceReference,
                                         const std::string &inputSource,
                                         int legacyChannel) {
  std::string result = "Auto";
  CNTV2Card card;
  if (!phAjaOpen(inputDeviceReference(deviceReference), card))
    return result;

  NTV2InputSourceSet sources;
  NTV2DeviceGetSupportedInputSources(card.GetDeviceID(), sources,
                                     NTV2_IOKINDS_ALL);
  std::erase_if(sources, [](NTV2InputSource source) {
    return !NTV2_INPUT_SOURCE_IS_SDI(source) &&
           !NTV2_INPUT_SOURCE_IS_HDMI(source);
  });
  NTV2InputSource source = phAjaInputSourceFromString(inputSource);
  if (!inputSourceIsSupported(source, sources)) {
    const NTV2InputSource preferred =
        NTV2ChannelToInputSource(phAjaChannel(legacyChannel), NTV2_IOKINDS_SDI);
    source =
        inputSourceIsSupported(preferred, sources)
            ? preferred
            : (sources.empty() ? NTV2_INPUTSOURCE_INVALID : *sources.begin());
  }
  const NTV2Channel channel = NTV2InputSourceToChannel(source);
  if (!NTV2_IS_VALID_CHANNEL(channel))
    return result;

  // What the capture can publish: BGRA8 converted from any of these, or a
  // YCbCr frame as it arrived (UYVY, v210) for a texture to convert on the
  // GPU. YUV10 is the one that keeps an HDR signal's ten bits.
  if (card.features().CanDoFrameBufferFormat(NTV2_FBF_ARGB) &&
      static_cast<UWord>(channel) < card.features().GetNumCSCs())
    result += "\nBGRA";
  if (card.features().CanDoFrameBufferFormat(NTV2_FBF_10BIT_RGB))
    result += "\nRGB10";
  if (card.features().CanDoFrameBufferFormat(NTV2_FBF_8BIT_YCBCR))
    result += "\nYUV8";
  if (card.features().CanDoFrameBufferFormat(NTV2_FBF_10BIT_YCBCR))
    result += "\nYUV10";
  return result;
}

std::string phAjaPixelFormatOptions(const std::string &deviceReference,
                                    NTV2Channel channel) {
  std::string result = "Auto";
  CNTV2Card card;
  const std::string reference = outputDeviceReference(deviceReference);
  if (!phAjaOpen(reference, card))
    return result;

  NTV2PixelFormats formats;
  NTV2DeviceGetSupportedPixelFormats(card.GetDeviceID(), formats);
  if (formats.contains(NTV2_FBF_ARGB) &&
      static_cast<UWord>(channel) < card.features().GetNumCSCs())
    result += "\nBGRA";
  if (formats.contains(NTV2_FBF_8BIT_YCBCR))
    result += "\nYUV8";
  if (formats.contains(NTV2_FBF_10BIT_YCBCR))
    result += "\nYUV10";
  return result;
}

NTV2FrameBufferFormat phAjaOutputFormatFromString(const std::string &name) {
  if (name == "BGRA")
    return NTV2_FBF_ARGB;
  if (name == "RGB10")
    return NTV2_FBF_10BIT_RGB;
  if (name == "YUV8" || name == "UYVY")
    return NTV2_FBF_8BIT_YCBCR;
  if (name == "YUV10")
    return NTV2_FBF_10BIT_YCBCR;
  return NTV2_FBF_INVALID;
}

PhYuvEncoding phAjaYuvEncoding(NTV2VideoFormat format,
                               NTV2VPIDColorimetry colorimetry) {
  PhYuvEncoding encoding;
  encoding.fullRange = false;
  if (NTV2_IS_SD_VIDEO_FORMAT(format))
    encoding.matrix = PhYuvMatrix::BT601;
  else if (colorimetry == NTV2_VPID_Color_UHDTV)
    encoding.matrix = PhYuvMatrix::BT2020;
  else
    encoding.matrix = PhYuvMatrix::BT709;
  return encoding;
}

NTV2VPIDColorimetry phAjaInputColorimetry(CNTV2Card &card,
                                          NTV2InputSource source) {
  ULWord a = 0, b = 0;
  if (!NTV2_INPUT_SOURCE_IS_SDI(source) ||
      !card.ReadSDIInVPID(NTV2InputSourceToChannel(source), a, b))
    return NTV2_VPID_Color_Unknown;
  const CNTV2VPID vpid(a);
  return vpid.IsValid() ? vpid.GetColorimetry() : NTV2_VPID_Color_Unknown;
}

PhColorSpace phAjaColorSpace(NTV2VPIDColorimetry colorimetry,
                             NTV2VPIDXferChars transfer) {
  PhColorSpace space;
  if (colorimetry == NTV2_VPID_Color_UHDTV)
    space.primaries = PhColorPrimaries::BT2020;
  if (transfer == NTV2_VPID_TC_PQ)
    space.transfer = PhColorTransfer::Pq;
  else if (transfer == NTV2_VPID_TC_HLG)
    space.transfer = PhColorTransfer::Hlg;
  return space;
}

PhAjaVpidColor phAjaVpidColor(const PhColorSpace &signal) {
  PhAjaVpidColor vpid;
  if (signal.transfer == PhColorTransfer::Pq)
    vpid.transfer = NTV2_VPID_TC_PQ;
  else if (signal.transfer == PhColorTransfer::Hlg)
    vpid.transfer = NTV2_VPID_TC_HLG;
  if (signal.primaries == PhColorPrimaries::BT2020)
    vpid.colorimetry = NTV2_VPID_Color_UHDTV;
  return vpid;
}

HDRRegValues phAjaHdrInfoFrame(const PhColorSpace &signal,
                               const PhHdrMetadata &metadata) {
  // Rounded to the field's unit and held to what sixteen bits take, so a
  // value outside the range a field can say is sent as its nearest.
  const auto field = [](double value, double unit) {
    return static_cast<uint16_t>(
        std::clamp(std::lround(value / unit), 0L, 65535L));
  };
  constexpr double kChromaticity = 0.00002;
  const auto primaries = phHdrMasteringPrimaries(metadata.masteringDisplay);
  HDRRegValues values;
  values.zero();
  values.redPrimaryX = field(primaries.red.x, kChromaticity);
  values.redPrimaryY = field(primaries.red.y, kChromaticity);
  values.greenPrimaryX = field(primaries.green.x, kChromaticity);
  values.greenPrimaryY = field(primaries.green.y, kChromaticity);
  values.bluePrimaryX = field(primaries.blue.x, kChromaticity);
  values.bluePrimaryY = field(primaries.blue.y, kChromaticity);
  values.whitePointX = field(primaries.white.x, kChromaticity);
  values.whitePointY = field(primaries.white.y, kChromaticity);
  values.maxMasteringLuminance = field(metadata.maxMasteringLuminance, 1.0);
  values.minMasteringLuminance = field(metadata.minMasteringLuminance, 0.0001);
  values.maxContentLightLevel = field(metadata.maxContentLightLevel, 1.0);
  values.maxFrameAverageLightLevel =
      field(metadata.maxFrameAverageLightLevel, 1.0);
  // CTA-861.3's EOTF numbering: 2 SMPTE ST 2084, 3 HLG.
  values.electroOpticalTransferFunction =
      signal.transfer == PhColorTransfer::Hlg ? 0x03 : 0x02;
  values.staticMetadataDescriptorID = 0x00; // type 1
  return values;
}

NTV2VPIDXferChars phAjaInputTransfer(CNTV2Card &card, NTV2InputSource source) {
  ULWord a = 0, b = 0;
  if (!NTV2_INPUT_SOURCE_IS_SDI(source) ||
      !card.ReadSDIInVPID(NTV2InputSourceToChannel(source), a, b))
    return NTV2_VPID_TC_Unspecified;
  const CNTV2VPID vpid(a);
  return vpid.IsValid() ? vpid.GetTransferCharacteristics()
                        : NTV2_VPID_TC_Unspecified;
}

NTV2ColorSpaceMatrixType phAjaCscMatrix(NTV2VideoFormat format) {
  return NTV2_IS_SD_VIDEO_FORMAT(format) ? NTV2_Rec601Matrix
                                         : NTV2_Rec709Matrix;
}

void phAjaConfigureCsc(CNTV2Card &card, NTV2Channel channel,
                       NTV2VideoFormat format) {
  card.SetColorSpaceMatrixSelect(phAjaCscMatrix(format), channel);
  card.SetColorSpaceRGBBlackRange(NTV2_CSC_RGB_RANGE_FULL, channel);
}

std::string phAjaOutputDestinationToString(NTV2OutputDestination destination) {
  if (!NTV2_IS_VALID_OUTPUT_DEST(destination) ||
      (!NTV2_OUTPUT_DEST_IS_SDI(destination) &&
       !NTV2_OUTPUT_DEST_IS_HDMI(destination)))
    return {};
  return NTV2OutputDestinationToString(destination, true);
}

NTV2OutputDestination
phAjaOutputDestinationFromString(const std::string &name) {
  if (name.empty() || name == "Auto")
    return NTV2_OUTPUTDESTINATION_INVALID;
  for (int value = 0; value < static_cast<int>(NTV2_NUM_OUTPUTDESTINATIONS);
       ++value) {
    const auto destination = static_cast<NTV2OutputDestination>(value);
    if (phAjaOutputDestinationToString(destination) == name)
      return destination;
  }
  return NTV2_OUTPUTDESTINATION_INVALID;
}

std::string phAjaOutputDestinationOptions(const std::string &deviceReference) {
  std::string result = "Auto";
  CNTV2Card card;
  const std::string reference = outputDeviceReference(deviceReference);
  if (!phAjaOpen(reference, card))
    return result;

  NTV2OutputDestinations destinations;
  NTV2DeviceGetSupportedOutputDests(card.GetDeviceID(), destinations);
  for (const NTV2OutputDestination destination : destinations) {
    const std::string name = phAjaOutputDestinationToString(destination);
    if (!name.empty())
      result += "\n" + name;
  }
  return result;
}
