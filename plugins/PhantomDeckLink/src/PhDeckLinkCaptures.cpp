#include "PhDeckLinkCaptures.hpp"
#include "PhDeckLinkCapture.hpp"
#include <mutex>
#include <unordered_map>

namespace {
std::mutex g_mutex;
// Weak, so the map never holds a card on its own: the holders decide, and this
// only makes sure they hold the *same* one.
std::unordered_map<std::string, std::weak_ptr<PhDeckLinkCapture>> g_captures;
} // namespace

std::shared_ptr<PhDeckLinkCapture>
PhDeckLinkCaptures::acquire(const std::string &deviceName) {
  std::lock_guard lock(g_mutex);
  auto it = g_captures.find(deviceName);
  if (it != g_captures.end())
    if (auto existing = it->second.lock())
      return existing;

  auto capture = std::make_shared<PhDeckLinkCapture>();
  capture->setDeviceName(deviceName);
  if (!capture->open())
    return nullptr;
  g_captures[deviceName] = capture;
  return capture;
}

void PhDeckLinkCaptures::collect() {
  std::lock_guard lock(g_mutex);
  std::erase_if(g_captures,
                [](const auto &entry) { return entry.second.expired(); });
}
