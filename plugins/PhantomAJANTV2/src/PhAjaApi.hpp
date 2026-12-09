#pragma once

#include <core/PhImage.hpp>
#include <render/PhOutputColor.hpp>

#include <string>
#include <vector>

#include <ntv2card.h>
#include <ntv2devicescanner.h>
#include <ntv2enums.h>
#include <ntv2formatdescriptor.h>
#include <ntv2signalrouter.h>
#include <ntv2utils.h>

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

// How a signal's YCbCr maps to RGB: BT.601 in standard definition, BT.709
// above it, unless an SDI input's VPID names BT.2020 (UHDTV). Video range:
// SDI and the cards' frame buffers carry no other.
PhYuvEncoding
phAjaYuvEncoding(NTV2VideoFormat format,
                 NTV2VPIDColorimetry colorimetry = NTV2_VPID_Color_Unknown);
// What an SDI input's VPID says of its colorimetry, or Unknown when there is
// no VPID to read (HDMI, older signals).
NTV2VPIDColorimetry phAjaInputColorimetry(CNTV2Card &card,
                                          NTV2InputSource source);
// What light a signal's RGB stands for, from its VPID: BT.2020 primaries for
// UHDTV colorimetry, PQ or HLG for those transfers; SDR BT.709 otherwise.
PhColorSpace phAjaColorSpace(NTV2VPIDColorimetry colorimetry,
                             NTV2VPIDXferChars transfer);
// What an SDI input's VPID says of its transfer (SDR, HLG, PQ), or
// Unspecified when there is no VPID to read.
NTV2VPIDXferChars phAjaInputTransfer(CNTV2Card &card, NTV2InputSource source);

// The other way: what an output's VPID (SMPTE ST 352) says of `signal`, which
// an SDI receiver reads to tell HDR from SDR. Always YCbCr luminance, the only
// form an HDR signal leaves the card in.
struct PhAjaVpidColor {
  NTV2VPIDXferChars transfer = NTV2_VPID_TC_SDR_TV;
  NTV2VPIDColorimetry colorimetry = NTV2_VPID_Color_Rec709;
  NTV2VPIDLuminance luminance = NTV2_VPID_Luminance_YCbCr;
};
PhAjaVpidColor phAjaVpidColor(const PhColorSpace &signal);

// HDMI's HDR InfoFrame for an HDR `signal` (CTA-861.3, static metadata type
// 1), in the card's register units: chromaticities in 0.00002, the mastering
// display's peak and the light levels in cd/m2, its black in 0.0001 cd/m2.
HDRRegValues phAjaHdrInfoFrame(const PhColorSpace &signal,
                               const PhHdrMetadata &metadata);
// The matrix for the card's own converter (CSC), used when a frame buffer is
// RGB and the wire YCbCr. It has BT.601 and BT.709 only.
NTV2ColorSpaceMatrixType phAjaCscMatrix(NTV2VideoFormat format);
// Point a channel's CSC at `format`'s matrix, with the frame buffer's RGB at
// full range (0-255 is black to white), as the compositor's is. The card
// otherwise keeps whatever the last application left there.
void phAjaConfigureCsc(CNTV2Card &card, NTV2Channel channel,
                       NTV2VideoFormat format);

// Physical SDI/HDMI connectors exposed by the selected playback device.
std::string phAjaOutputDestinationOptions(const std::string &deviceReference);
std::string phAjaOutputDestinationToString(NTV2OutputDestination destination);
NTV2OutputDestination phAjaOutputDestinationFromString(const std::string &name);
