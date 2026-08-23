#include "PhDeckLinkApi.hpp"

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

} // namespace

std::string phDeckLinkDisplayName(IDeckLink &device) {
  return deckLinkString(
      [&](NativeDeckLinkString *name) { return device.GetDisplayName(name); });
}

std::string phDeckLinkModeName(IDeckLinkDisplayMode &mode) {
  return deckLinkString(
      [&](NativeDeckLinkString *name) { return mode.GetName(name); });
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
