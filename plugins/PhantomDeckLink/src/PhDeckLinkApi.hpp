#pragma once

// The one place the SDK headers are pulled in, so their prerequisites and the
// platform differences are stated once.
#include <cstddef>
#include <cstdint>
#include <string>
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

// DeckLink strings are BSTR on Windows, CFStringRef on macOS and allocated
// UTF-8 C strings on Linux. These helpers keep that ABI difference in one
// translation unit and always return UTF-8.
std::string phDeckLinkDisplayName(IDeckLink &device);
std::string phDeckLinkModeName(IDeckLinkDisplayMode &mode);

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
void *phDeckLinkOpen(REFIID interfaceId, const std::string &deviceName,
                     std::string *outResolvedName = nullptr);

// Open the output interface of the named device.
inline IDeckLinkOutput *
phDeckLinkOpenOutput(const std::string &deviceName,
                     std::string *outResolvedName = nullptr) {
  return static_cast<IDeckLinkOutput *>(
      phDeckLinkOpen(IID_IDeckLinkOutput, deviceName, outResolvedName));
}
