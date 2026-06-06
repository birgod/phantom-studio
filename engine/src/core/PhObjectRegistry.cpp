#include "PhObjectRegistry.hpp"
#include <mutex>
#include <unordered_map>

namespace {
// Function-local statics to avoid static init-order issues.
std::mutex &registryMutex() {
  static std::mutex m;
  return m;
}
std::unordered_map<std::string, PhObject *> &registryMap() {
  static std::unordered_map<std::string, PhObject *> m;
  return m;
}
} // namespace

namespace PhObjectRegistry {

PhObject *resolve(const std::string &id) {
  if (id.empty())
    return nullptr;
  std::lock_guard<std::mutex> lock(registryMutex());
  auto &map = registryMap();
  auto it = map.find(id);
  return it != map.end() ? it->second : nullptr;
}

std::size_t count() {
  std::lock_guard<std::mutex> lock(registryMutex());
  return registryMap().size();
}

void registerObject(const std::string &id, PhObject *object) {
  if (id.empty() || !object)
    return;
  std::lock_guard<std::mutex> lock(registryMutex());
  registryMap()[id] = object;
}

void unregisterObject(const std::string &id, PhObject *object) {
  if (id.empty())
    return;
  std::lock_guard<std::mutex> lock(registryMutex());
  auto &map = registryMap();
  auto it = map.find(id);
  if (it != map.end() && it->second == object)
    map.erase(it);
}

} // namespace PhObjectRegistry
