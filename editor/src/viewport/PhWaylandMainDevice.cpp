// Mesa's Vulkan decides whether the compositor is on its GPU by comparing the
// main device of the compositor's dma-buf feedback with the GPU's own DRM
// nodes. On a Raspberry Pi the compositor names the display's node (vc4), and
// the GPU (v3d) is a device of its own, so every swapchain there is taken for
// one across GPUs: LINEAR buffers, a copy of each frame into them, and a
// compositor that copies them back to draw them. The driver can present on the
// display's node all the same, but the Wayland path does not ask it
// (Mesa 26.2).
//
// Vulkan offers no way to say otherwise, so the feedback is corrected on its
// way to Mesa. Mesa calls wl_proxy_add_listener by name, and this library comes
// first in the lookup: before the engine, which carries a libwayland-client of
// its own (SDL's), and before the system's. All other listeners go through
// untouched. PH_WAYLAND_MAIN_DEVICE=0 leaves the feedback alone, for telling a
// fault here from one in what is drawn.
#if defined(__linux__)

#include "core/PhLog.hpp"

#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <mutex>
#include <string>
#include <unordered_map>

#include <dlfcn.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/types.h>

namespace {

using Slot = void (*)();

// wl_array, as libwayland-client lays it out.
struct WaylandArray {
  size_t size;
  size_t alloc;
  void *data;
};

struct Wayland {
  int (*addListener)(void *, Slot *, void *) = nullptr;
  const void *(*getListener)(void *) = nullptr;
  const char *(*getClass)(void *) = nullptr;
};

// What the caller would have got without this library; if nothing later in the
// lookup has it, the system's, which Qt's platform plugin loaded privately.
void *nextDefinition(const char *name) {
  if (void *function = dlsym(RTLD_NEXT, name))
    return function;
  void *library = dlopen("libwayland-client.so.0", RTLD_LAZY);
  return library ? dlsym(library, name) : nullptr;
}

const Wayland &wayland() {
  static const Wayland functions = [] {
    Wayland w;
    w.addListener = reinterpret_cast<decltype(w.addListener)>(
        nextDefinition("wl_proxy_add_listener"));
    w.getListener = reinterpret_cast<decltype(w.getListener)>(
        nextDefinition("wl_proxy_get_listener"));
    w.getClass = reinterpret_cast<decltype(w.getClass)>(
        nextDefinition("wl_proxy_get_class"));
    return w;
  }();
  return functions;
}

// zwp_linux_dmabuf_feedback_v1's events, in the protocol's order.
constexpr size_t kFeedbackEvents = 7;
constexpr size_t kMainDeviceEvent = 2;

// What the proxy is given in place of the caller's listener.
struct FeedbackListener {
  Slot events[kFeedbackEvents];
  Slot mainDevice;
};

std::string driverAt(const std::filesystem::path &device) {
  std::error_code error;
  const auto driver = std::filesystem::read_symlink(device / "driver", error);
  return error ? std::string() : driver.filename().string();
}

// The GPU's render node when `device` is a Raspberry Pi's display, else
// `device`.
dev_t gpuBehind(dev_t device) {
  const std::string display =
      std::format("/sys/dev/char/{}:{}/device", major(device), minor(device));
  if (driverAt(display) != "vc4-drm")
    return device;

  std::error_code error;
  for (const auto &entry :
       std::filesystem::directory_iterator("/sys/class/drm", error)) {
    const std::string name = entry.path().filename().string();
    if (!name.starts_with("renderD") ||
        driverAt(entry.path() / "device") != "v3d")
      continue;
    struct stat node{};
    if (stat(("/dev/dri/" + name).c_str(), &node) != 0)
      continue;
    static std::atomic<bool> said{false};
    if (!said.exchange(true))
      PH_LOG_INFO("Wayland: the compositor's main device is the display's "
                  "({}:{}); telling Vulkan it is the GPU's ({}:{})",
                  major(device), minor(device), major(node.st_rdev),
                  minor(node.st_rdev));
    return node.st_rdev;
  }
  return device;
}

void onMainDevice(void *data, void *feedback, WaylandArray *device) {
  const auto *listener =
      static_cast<const FeedbackListener *>(wayland().getListener(feedback));
  WaylandArray corrected = *device;
  dev_t node{};
  if (device->size == sizeof(node)) {
    std::memcpy(&node, device->data, sizeof(node));
    node = gpuBehind(node);
    corrected.data = &node;
  }
  reinterpret_cast<void (*)(void *, void *, WaylandArray *)>(
      listener->mainDevice)(data, feedback, &corrected);
}

// One for each listener asked about: they are static, and there are a few.
Slot *correctedListener(Slot *implementation) {
  static std::mutex mutex;
  static std::unordered_map<Slot *, FeedbackListener> listeners;
  std::lock_guard lock(mutex);
  auto [it, inserted] = listeners.try_emplace(implementation);
  if (inserted) {
    std::memcpy(it->second.events, implementation, sizeof(it->second.events));
    it->second.mainDevice = implementation[kMainDeviceEvent];
    it->second.events[kMainDeviceEvent] = reinterpret_cast<Slot>(&onMainDevice);
  }
  return it->second.events;
}

bool correctsFeedback() {
  static const bool corrects = [] {
    const char *setting = std::getenv("PH_WAYLAND_MAIN_DEVICE");
    return !setting || std::strcmp(setting, "0") != 0;
  }();
  return corrects;
}

} // namespace

extern "C" __attribute__((visibility("default"))) int
wl_proxy_add_listener(void *proxy, Slot *implementation, void *data) {
  const Wayland &w = wayland();
  if (!w.addListener)
    return -1;
  if (w.getClass && w.getListener && correctsFeedback() &&
      std::strcmp(w.getClass(proxy), "zwp_linux_dmabuf_feedback_v1") == 0 &&
      implementation[kMainDeviceEvent])
    implementation = correctedListener(implementation);
  return w.addListener(proxy, implementation, data);
}

#endif
