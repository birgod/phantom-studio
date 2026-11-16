#include "core/PhObjectRegistry.hpp"

#include <mutex>
#include <unordered_map>

namespace {
// Function-local statics settle initialization order; these are additionally
// never destroyed, which settles destruction order.
//
// The registry has to outlive every PhObject, and at exit it does not: it is
// first touched when the first object is created, so it is constructed after
// the PhEngine singleton and therefore destroyed before it. PhEngine's own
// destructor then finalizes its subsystems, each ~PhObject calls
// unregisterObject(), and the map and mutex it reaches are already gone.
//
// Leaking them is the fix, not a concession: they are process-lifetime state,
// and the memory returns to the OS at exit either way.
std::mutex &registryMutex() {
  static auto *m = new std::mutex();
  return *m;
}
std::unordered_map<std::string, PhObject *> &registryMap() {
  static auto *m = new std::unordered_map<std::string, PhObject *>();
  return *m;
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
