#include "device/webcamera/PhWebCameraDevices.hpp"

#include "device/webcamera/PhWebCamera.hpp"

#include <mutex>
#include <unordered_map>

namespace {
std::mutex g_mutex;
// Weak, so the map never keeps a camera open on its own: the holders decide,
// and this only makes sure they hold the *same* one.
std::unordered_map<std::string, std::weak_ptr<PhWebCamera>> g_cameras;

std::string keyOf(const std::string &deviceName, const std::string &formatKey) {
  // A newline cannot appear in either, so the two cannot run together into a
  // key that means something else.
  return deviceName + "\n" + formatKey;
}
} // namespace

std::shared_ptr<PhWebCamera>
PhWebCameraDevices::acquire(const std::string &deviceName,
                            const std::string &formatKey) {
  const std::string key = keyOf(deviceName, formatKey);

  std::lock_guard lock(g_mutex);
  auto it = g_cameras.find(key);
  if (it != g_cameras.end())
    if (auto existing = it->second.lock())
      return existing;

  auto camera = std::make_shared<PhWebCamera>();
  camera->setDeviceName(deviceName);
  camera->setFormatKey(formatKey);
  camera->open();
  g_cameras[key] = camera;
  return camera;
}

void PhWebCameraDevices::collect() {
  std::lock_guard lock(g_mutex);
  std::erase_if(g_cameras,
                [](const auto &entry) { return entry.second.expired(); });
}
