#include "PhDeckLinkCaptures.hpp"

#include "PhDeckLinkCapture.hpp"

#include <mutex>
#include <unordered_map>

namespace {
std::mutex g_mutex;
// Weak, so the map never holds a card on its own: the holders decide, and this
// only makes sure they hold the *same* one.
std::unordered_map<std::string, std::weak_ptr<PhDeckLinkCapture>> g_captures;

std::string normalizedDevice(const std::string &requested) {
  if (!requested.empty() && requested != "Auto")
    return requested;
  const auto devices = phDeckLinkInputDevices();
  return devices.empty() ? std::string() : devices.front().name;
}

} // namespace

std::shared_ptr<PhDeckLinkCapture> PhDeckLinkCaptures::acquire(
    const std::string &deviceName, const std::string &inputFormat,
    const std::string &pixelFormat, const std::string &inputConnection) {
  std::lock_guard lock(g_mutex);
  const std::string device = normalizedDevice(deviceName);
  const std::string format = inputFormat.empty() ? "Auto" : inputFormat;
  const std::string pixel = pixelFormat.empty() ? "Auto" : pixelFormat;
  const std::string connection =
      inputConnection.empty() ? "Auto" : inputConnection;
  auto it = g_captures.find(device);
  if (it != g_captures.end()) {
    if (auto existing = it->second.lock()) {
      if (existing->inputFormat() == format &&
          existing->pixelFormat() == pixel &&
          existing->inputConnection() == connection)
        return existing;

      // Media consumers can keep the shared capture alive after the resource
      // property changes. Reconfigure that same object so we do not try to
      // open a second, mutually-exclusive input on the card.
      const std::string oldFormat = existing->inputFormat();
      const std::string oldPixel = existing->pixelFormat();
      const std::string oldConnection = existing->inputConnection();
      existing->close();
      existing->setInputConnection(connection);
      existing->setInputFormat(format);
      existing->setPixelFormat(pixel);
      if (existing->open())
        return existing;

      // Leave existing consumers usable when the newly requested combination
      // cannot be started.
      existing->setInputFormat(oldFormat);
      existing->setPixelFormat(oldPixel);
      existing->setInputConnection(oldConnection);
      existing->open();
      return nullptr;
    }
  }

  auto capture = std::make_shared<PhDeckLinkCapture>();
  capture->setDeviceName(device);
  capture->setInputConnection(connection);
  capture->setInputFormat(format);
  capture->setPixelFormat(pixel);
  if (!capture->open())
    return nullptr;
  g_captures[device] = capture;
  return capture;
}

void PhDeckLinkCaptures::collect() {
  std::lock_guard lock(g_mutex);
  std::erase_if(g_captures,
                [](const auto &entry) { return entry.second.expired(); });
}
