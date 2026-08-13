#include "PhDeckLinkApi.hpp"

namespace {

// The iterator is the entry point the dispatch source provides; it returns null
// when the driver is not installed, which is how a machine with no Desktop
// Video says so.
IDeckLinkIterator *makeIterator() { return CreateDeckLinkIteratorInstance(); }

std::string displayNameOf(IDeckLink &device) {
  const char *name = nullptr;
  if (device.GetDisplayName(&name) != S_OK || !name)
    return {};
  std::string result(name);
  // The driver allocated it; on Linux that means plain free().
  free(const_cast<char *>(name));
  return result;
}

} // namespace

std::vector<PhDeckLinkDeviceInfo> phDeckLinkDevices() {
  std::vector<PhDeckLinkDeviceInfo> devices;
  IDeckLinkIterator *iterator = makeIterator();
  if (!iterator)
    return devices;

  IDeckLink *device = nullptr;
  while (iterator->Next(&device) == S_OK) {
    IDeckLinkOutput *output = nullptr;
    // Capture-only cards exist, so having an output interface is the question,
    // not having a device.
    if (device->QueryInterface(IID_IDeckLinkOutput,
                               reinterpret_cast<void **>(&output)) == S_OK) {
      devices.push_back({displayNameOf(*device)});
      phDeckLinkRelease(output);
    }
    phDeckLinkRelease(device);
  }
  phDeckLinkRelease(iterator);
  return devices;
}

IDeckLinkOutput *phDeckLinkOpenOutput(const std::string &deviceName,
                                      std::string *outResolvedName) {
  IDeckLinkIterator *iterator = makeIterator();
  if (!iterator)
    return nullptr;

  IDeckLinkOutput *found = nullptr;
  IDeckLink *device = nullptr;
  while (!found && iterator->Next(&device) == S_OK) {
    const std::string name = displayNameOf(*device);
    if (deviceName.empty() || name == deviceName) {
      IDeckLinkOutput *output = nullptr;
      if (device->QueryInterface(IID_IDeckLinkOutput,
                                 reinterpret_cast<void **>(&output)) == S_OK) {
        found = output;
        if (outResolvedName)
          *outResolvedName = name;
      }
    }
    phDeckLinkRelease(device);
  }
  phDeckLinkRelease(iterator);
  return found;
}
