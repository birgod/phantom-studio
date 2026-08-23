#pragma once

#include <ntv2card.h>
#include <ntv2devicescanner.h>
#include <ntv2enums.h>
#include <ntv2formatdescriptor.h>
#include <ntv2signalrouter.h>
#include <ntv2utils.h>

#include <string>
#include <vector>

// Stable reference and human-readable details for one locally installed AJA
// device. The reference is accepted by CNTV2DeviceScanner and normally uses a
// serial number, so it survives device ordering changes.
struct PhAjaDeviceInfo {
  std::string reference;
  std::string displayName;
  std::string modelName;
  int inputCount = 0;
  int outputCount = 0;
  bool canCapture = false;
  bool canPlayback = false;
};

// Every AJA device visible through the installed driver, in scanner order.
std::vector<PhAjaDeviceInfo> phAjaDevices();
std::vector<PhAjaDeviceInfo> phAjaOutputDevices();

// Open one device by scanner reference. Empty means the first device. The
// resolved reference is the stable name of the device actually opened.
bool phAjaOpen(const std::string &deviceReference, CNTV2Card &card,
               std::string *resolvedReference = nullptr);

// The device channel number used by public resources is zero based.
NTV2Channel phAjaChannel(int channel);

// The application identity used for reference-counted device ownership.
ULWord phAjaAppSignature();
int32_t phAjaProcessId();

// Share one AJA device safely between channels owned by this process. The
// original device task mode is restored only after the final local user exits.
bool phAjaAcquire(CNTV2Card &card);
void phAjaRelease(CNTV2Card &card);

// Choose the highest-rate supported format whose visible raster is exactly the
// requested size. NTV2_FORMAT_UNKNOWN means the device has no such mode.
NTV2VideoFormat phAjaChooseVideoFormat(CNTV2Card &card, int width, int height);

// Stable, human-readable names used by the output resource. Concrete choices
// are limited to capabilities reported by the selected device. "Auto" remains
// available for unconfigured and legacy resources.
std::string phAjaOutputDeviceOptions();
std::string phAjaVideoFormatOptions(const std::string &deviceReference);
std::string phAjaVideoFormatToString(NTV2VideoFormat format);
NTV2VideoFormat phAjaVideoFormatFromString(const std::string &name);

// Physical SDI/HDMI connectors exposed by the selected capture device.
std::string phAjaInputSourceOptions(const std::string &deviceReference);
std::string phAjaInputSourceToString(NTV2InputSource source);
NTV2InputSource phAjaInputSourceFromString(const std::string &name);

// Capture choices are kept separate from the playback helpers because an
// input-only device must remain usable when "Auto" is selected.
std::string phAjaInputVideoFormatOptions(const std::string &deviceReference);
std::string phAjaInputPixelFormatOptions(const std::string &deviceReference,
                                         const std::string &inputSource,
                                         int legacyChannel);

// Frame-buffer formats that the compositor can feed. AJA calls BGRA byte data
// NTV2_FBF_ARGB on little-endian hosts. YUV10 is packed 10-bit YCbCr (v210),
// though a BGRA8 compositor source still contains at most 8 bits of precision.
std::string phAjaPixelFormatOptions(const std::string &deviceReference,
                                    NTV2Channel channel);
NTV2FrameBufferFormat phAjaOutputFormatFromString(const std::string &name);

// Physical SDI/HDMI connectors exposed by the selected playback device.
std::string phAjaOutputDestinationOptions(const std::string &deviceReference);
std::string phAjaOutputDestinationToString(NTV2OutputDestination destination);
NTV2OutputDestination phAjaOutputDestinationFromString(const std::string &name);
