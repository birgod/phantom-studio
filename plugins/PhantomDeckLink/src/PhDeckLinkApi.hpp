#pragma once

// The one place the SDK headers are pulled in, so their prerequisites and the
// platform differences are stated once.
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <DeckLinkAPI.h>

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

// Devices with an output interface, in driver order. Empty when the Desktop
// Video driver is not installed or no card is fitted -- both are ordinary
// answers, not errors: the SDK's dispatch dlopens the driver at runtime, so
// this is where "no DeckLink here" is discovered.
std::vector<PhDeckLinkDeviceInfo> phDeckLinkDevices();

// Open the output interface of the named device (empty = the first one that has
// output). Null when there is none. The caller releases it.
IDeckLinkOutput *phDeckLinkOpenOutput(const std::string &deviceName,
                                      std::string *outResolvedName = nullptr);
