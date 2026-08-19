#include "PhAjaApi.hpp"

#include <ajabase/system/process.h>

#include <algorithm>
#include <mutex>
#include <unordered_map>

namespace {

struct DeviceLease {
  int references = 0;
  NTV2TaskMode savedTaskMode = NTV2_DISABLE_TASKS;
};

std::mutex deviceLeasesMutex;
std::unordered_map<std::string, DeviceLease> deviceLeases;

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
