#include "PhGPhoto2Library.hpp"

#include <core/PhLog.hpp>
#include <os/PhEnvironment.hpp>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <format>

#include <dlfcn.h>
#include <gphoto2/gphoto2.h>
#include <libusb.h>

void phGPhoto2UseLibraries(const std::string &camlibs,
                           const std::string &iolibs) {
  // The library's own names for them are behind _GPHOTO2_INTERNAL_CODE.
  PhEnvironment::set("CAMLIBS", camlibs);
  PhEnvironment::set("IOLIBS", iolibs);
}

bool phGPhoto2UseBundledLibraries() {
  // From the module rather than the plugin server, which only answers for the
  // engine's own server.
  Dl_info info{};
  if (!dladdr(reinterpret_cast<void *>(&phGPhoto2UseBundledLibraries), &info) ||
      !info.dli_fname)
    return false;
  std::error_code ec;
  const auto directory =
      std::filesystem::canonical(info.dli_fname, ec).parent_path();
  if (ec || !std::filesystem::exists(directory / "camlibs"))
    return false;
  phGPhoto2UseLibraries((directory / "camlibs").string(),
                        (directory / "iolibs").string());
  return true;
}

std::timed_mutex &phGPhoto2LoadMutex() {
  static std::timed_mutex mutex;
  return mutex;
}

std::string phGPhoto2UsbPortPath(const std::string &port) {
  int bus = 0, address = 0;
  if (std::sscanf(port.c_str(), "usb:%d,%d", &bus, &address) != 2)
    return {};
  libusb_context *context = nullptr;
  if (libusb_init(&context) != 0)
    return {};
  std::string path;
  libusb_device **devices = nullptr;
  const ssize_t count = libusb_get_device_list(context, &devices);
  for (ssize_t i = 0; i < count; ++i) {
    if (libusb_get_bus_number(devices[i]) != bus ||
        libusb_get_device_address(devices[i]) != address)
      continue;
    uint8_t numbers[8];
    const int depth = libusb_get_port_numbers(devices[i], numbers, 8);
    path = std::to_string(bus);
    for (int n = 0; n < depth; ++n)
      path += (n == 0 ? "-" : ".") + std::to_string(numbers[n]);
    break;
  }
  if (count >= 0)
    libusb_free_device_list(devices, 1);
  libusb_exit(context);
  return path;
}

std::vector<PhGPhoto2Found> phGPhoto2ListCameras() {
  static std::mutex lastMutex;
  static std::vector<PhGPhoto2Found> last;

  std::unique_lock<std::timed_mutex> load(phGPhoto2LoadMutex(),
                                          std::chrono::milliseconds(200));
  if (!load.owns_lock()) {
    std::lock_guard<std::mutex> lock(lastMutex);
    return last;
  }

  std::vector<PhGPhoto2Found> cameras;
  CameraList *list = nullptr;
  if (gp_list_new(&list) < GP_OK)
    return cameras;
  GPContext *context = gp_context_new();
  const int count = gp_camera_autodetect(list, context);
  load.unlock();
  for (int i = 0; i < count; ++i) {
    const char *model = nullptr;
    const char *port = nullptr;
    if (gp_list_get_name(list, i, &model) < GP_OK ||
        gp_list_get_value(list, i, &port) < GP_OK)
      continue;
    const std::string usb = phGPhoto2UsbPortPath(port);
    cameras.push_back(
        {std::format("{}@{}", model, usb.empty() ? std::string(port) : usb),
         model, port});
  }
  gp_context_unref(context);
  gp_list_free(list);

  std::lock_guard<std::mutex> lock(lastMutex);
  last = cameras;
  return cameras;
}
