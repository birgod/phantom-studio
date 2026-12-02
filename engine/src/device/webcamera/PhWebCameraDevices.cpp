#include "device/webcamera/PhWebCameraDevices.hpp"

#include "core/PhLog.hpp"
#include "device/webcamera/PhWebCamera.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <mutex>
#include <set>
#include <unordered_map>
#include <vector>

#include <SDL3/SDL.h>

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

void PhWebCameraDevices::update() {
#if defined(__linux__)
  using Clock = std::chrono::steady_clock;
  static Clock::time_point looked{};
  // Each node with when it was made, as the last rescan found them: a camera
  // plugged back in often gets the very names it had.
  static std::set<std::pair<std::string, int64_t>> known;
  const auto now = Clock::now();
  if (now - looked < std::chrono::seconds(1))
    return;
  looked = now;

  std::vector<std::shared_ptr<PhWebCamera>> live;
  {
    std::lock_guard lock(g_mutex);
    for (auto &[key, weak] : g_cameras)
      if (auto camera = weak.lock())
        live.push_back(std::move(camera));
  }
  std::set<std::pair<std::string, int64_t>> devices;
  std::error_code error;
  for (const auto &entry : std::filesystem::directory_iterator("/dev", error))
    if (entry.path().filename().string().rfind("video", 0) == 0) {
      std::error_code timeError;
      const auto made = std::filesystem::last_write_time(entry, timeError);
      devices.emplace(entry.path().string(),
                      timeError ? 0 : made.time_since_epoch().count());
    }
  // Against the devices as the last rescan found them, not as last looked
  // at: ⚠️ a camera often comes back before its capture has given it up, and
  // a change already taken in would then never be acted on.
  if (devices == known || std::none_of(live.begin(), live.end(), [](auto &c) {
        return c->isWaitingForMissing();
      }))
    return;
  known = std::move(devices);

  PH_LOG_INFO("PhWebCamera: video devices changed, looking for cameras again");
  std::vector<std::shared_ptr<PhWebCamera>> reopen;
  for (auto &camera : live)
    if (camera->isCapturing()) {
      camera->close();
      reopen.push_back(camera);
    }
  SDL_QuitSubSystem(SDL_INIT_CAMERA);
  if (!SDL_InitSubSystem(SDL_INIT_CAMERA))
    PH_LOG_WARN("PhWebCamera: the camera subsystem did not start again: {}",
                SDL_GetError());
  for (auto &camera : reopen)
    camera->open();
#endif
}

void PhWebCameraDevices::collect() {
  std::lock_guard lock(g_mutex);
  std::erase_if(g_cameras,
                [](const auto &entry) { return entry.second.expired(); });
}
