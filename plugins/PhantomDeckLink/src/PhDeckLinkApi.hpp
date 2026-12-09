#pragma once

// The one place the SDK headers are pulled in, so their prerequisites and the
// platform differences are stated once.
#include <core/PhImage.hpp>
#include <render/PhOutputColor.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
// DeckLinkAPI.h includes the Windows SDK headers. Keep their min/max macros
// from breaking calls to the C++ standard library in plugin translation units.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif
#endif

#include <DeckLinkAPI.h>

#ifdef _WIN32
using PhDeckLinkBool = BOOL;
#else
using PhDeckLinkBool = bool;
#endif

// COM's reference counting reaches Linux through the SDK's own emulation, so
// every interface here is released by hand. This makes that one line.
template <typename T> void phDeckLinkRelease(T *&object) {
  if (object) {
    object->Release();
    object = nullptr;
  }
}

// A DeckLink device that can send pictures out.
struct PhDeckLinkDeviceInfo {
  std::string name; // display name, as the driver reports it
};

struct PhDeckLinkOutputModeInfo {
  std::string name;
  BMDDisplayMode mode = bmdModeUnknown;
  int width = 0;
  int height = 0;
  BMDTimeValue frameDuration = 0;
  BMDTimeScale timeScale = 0;
  bool supportsBgra = false;
  bool supportsYuv8 = false;
  bool supportsYuv10 = false; // v210: what an HDR signal goes out as
};

struct PhDeckLinkInputModeInfo {
  std::string name;
  BMDDisplayMode mode = bmdModeUnknown;
  int width = 0;
  int height = 0;
  BMDTimeValue frameDuration = 0;
  BMDTimeScale timeScale = 0;
  bool supportsBgra = false;
  bool supportsYuv8 = false;
  bool supportsRgb8 = false;
  bool supportsRgb10 = false;
  bool supportsYuv10 = false; // v210: what keeps an HDR signal's ten bits
};

struct PhDeckLinkInputConnectionInfo {
  std::string name;
  BMDVideoConnection connection = bmdVideoConnectionUnspecified;
};

// DeckLink strings are BSTR on Windows, CFStringRef on macOS and allocated
// UTF-8 C strings on Linux. These helpers keep that ABI difference in one
// translation unit and always return UTF-8.
std::string phDeckLinkDisplayName(IDeckLink &device);
std::string phDeckLinkModeName(IDeckLinkDisplayMode &mode);

// Property-editor options and their SDK values. Auto is represented by
// bmdFormatUnspecified and chooses a format the selected mode supports.
std::string phDeckLinkOutputDeviceOptions();
std::string phDeckLinkOutputFormatOptions(const std::string &deviceName,
                                          const std::string &pixelFormat);
std::string phDeckLinkPixelFormatOptions(const std::string &deviceName,
                                         const std::string &outputFormat);
BMDPixelFormat phDeckLinkPixelFormatFromString(const std::string &name);
std::string phDeckLinkPixelFormatToString(BMDPixelFormat format);

std::vector<PhDeckLinkOutputModeInfo>
phDeckLinkOutputModes(IDeckLinkOutput &output);
std::vector<PhDeckLinkOutputModeInfo>
phDeckLinkOutputModes(const std::string &deviceName);

// Resolve the two user-facing format properties to a combination the selected
// card actually supports. Auto mode keeps the old 1080 raster preference, but
// the returned mode supplies the real resolution and exact frame ratio.
bool phDeckLinkResolveOutputMode(IDeckLinkOutput &output,
                                 const std::string &outputFormat,
                                 const std::string &pixelFormat,
                                 int preferredWidth, int preferredHeight,
                                 PhDeckLinkOutputModeInfo &resolvedMode,
                                 BMDPixelFormat &resolvedPixelFormat);
bool phDeckLinkResolveOutputMode(const std::string &deviceName,
                                 const std::string &outputFormat,
                                 const std::string &pixelFormat,
                                 int preferredWidth, int preferredHeight,
                                 PhDeckLinkOutputModeInfo &resolvedMode,
                                 BMDPixelFormat &resolvedPixelFormat);

// Input-side property options. Auto format enables signal-format detection on
// cards that support it; an explicit format fixes the capture raster and rate.
std::string phDeckLinkInputDeviceOptions();
std::string phDeckLinkInputConnectionOptions(const std::string &deviceName);
std::string
phDeckLinkInputFormatOptions(const std::string &deviceName,
                             const std::string &pixelFormat,
                             const std::string &inputConnection = "Auto");
std::string
phDeckLinkInputPixelFormatOptions(const std::string &deviceName,
                                  const std::string &inputFormat,
                                  const std::string &inputConnection = "Auto");
std::vector<PhDeckLinkInputConnectionInfo>
phDeckLinkInputConnections(const std::string &deviceName);
BMDVideoConnection phDeckLinkInputConnectionFromString(const std::string &name);
std::string phDeckLinkInputConnectionToString(BMDVideoConnection connection);
std::vector<PhDeckLinkInputModeInfo> phDeckLinkInputModes(
    IDeckLinkInput &input,
    BMDVideoConnection connection = bmdVideoConnectionUnspecified);
std::vector<PhDeckLinkInputModeInfo>
phDeckLinkInputModes(const std::string &deviceName,
                     const std::string &inputConnection = "Auto");
bool phDeckLinkResolveInputMode(IDeckLinkInput &input,
                                BMDVideoConnection inputConnection,
                                const std::string &inputFormat,
                                const std::string &pixelFormat,
                                BMDDisplayMode preferredMode,
                                PhDeckLinkInputModeInfo &resolvedMode,
                                BMDPixelFormat &resolvedPixelFormat);

// What an HDR frame says of itself, as DeckLink frame metadata: the EOTF in
// CTA-861.3's numbering (2 PQ, 3 HLG), the colorspace, and SMPTE ST 2086's
// mastering display with CTA-861.3's light levels from `metadata`.
struct PhDeckLinkHdrMetadata {
  std::vector<std::pair<BMDDeckLinkFrameMetadataID, int64_t>> ints;
  std::vector<std::pair<BMDDeckLinkFrameMetadataID, double>> floats;
};
PhDeckLinkHdrMetadata phDeckLinkHdrMetadata(const PhColorSpace &signal,
                                            const PhHdrMetadata &metadata);

// Write it into a frame and flag the frame as carrying it. False when the
// driver takes none of it, or not all.
bool phDeckLinkStampHdrMetadata(IDeckLinkMutableVideoFrame &frame,
                                const PhDeckLinkHdrMetadata &metadata);

// Devices carrying the given interface, in driver order. Empty when the Desktop
// Video driver is not installed or no card is fitted -- both are ordinary
// answers, not errors: the SDK's dispatch dlopens the driver at runtime, so
// this is where "no DeckLink here" is discovered.
//
// Which interface matters: capture-only and playback-only cards both exist, so
// having a device is not the question.
std::vector<PhDeckLinkDeviceInfo> phDeckLinkDevices(REFIID interfaceId);

// Devices that can send pictures out.
inline std::vector<PhDeckLinkDeviceInfo> phDeckLinkDevices() {
  return phDeckLinkDevices(IID_IDeckLinkOutput);
}

// Open one interface of the named device (empty = the first that has it). Null
// when there is none. The caller releases it.
IDeckLink *phDeckLinkOpenDevice(REFIID interfaceId,
                                const std::string &deviceName,
                                std::string *outResolvedName = nullptr);

void *phDeckLinkOpen(REFIID interfaceId, const std::string &deviceName,
                     std::string *outResolvedName = nullptr);

// Open the output interface of the named device.
inline IDeckLinkOutput *
phDeckLinkOpenOutput(const std::string &deviceName,
                     std::string *outResolvedName = nullptr) {
  return static_cast<IDeckLinkOutput *>(
      phDeckLinkOpen(IID_IDeckLinkOutput, deviceName, outResolvedName));
}
