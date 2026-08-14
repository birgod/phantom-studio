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
      devices.push_back({displayNameOf(*device)});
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
    const std::string name = displayNameOf(*device);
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
