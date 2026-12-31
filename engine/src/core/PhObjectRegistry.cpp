#include "core/PhObjectRegistry.hpp"

#include <atomic>
#include <mutex>
#include <ranges>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {
// Function-local statics settle initialization order; these are additionally
// never destroyed, which settles destruction order.
//
// The registry has to outlive every PhObject, and at exit it does not: it is
// first touched when the first object is created, so it is constructed after
// the PhEngine singleton and therefore destroyed before it. PhEngine's own
// destructor then finalizes its subsystems, each ~PhObject calls
// PhObjectRegistry::remove(), and the map and mutex it reaches are already
// gone.
//
// Leaking them is the fix, not a concession: they are process-lifetime state,
// and the memory returns to the OS at exit either way.
std::mutex &registryMutex() {
  static auto *m = new std::mutex();
  return *m;
}
// Oldest first under one id.
using Cells = std::vector<std::shared_ptr<const PhObjectCell>>;
std::unordered_map<std::string, Cells> &registryMap() {
  static auto *m = new std::unordered_map<std::string, Cells>();
  return *m;
}
std::atomic<uint64_t> renameCount{0};
std::atomic<uint64_t> namingCount{0};
} // namespace

namespace PhObjectRegistry {

uint64_t renames() { return renameCount.load(); }

void noteRename() { ++renameCount; }

uint64_t namings() { return namingCount.load(); }

void noteNaming() { ++namingCount; }

PhRef<PhObject> find(const std::string &id) {
  PhRef<PhObject> found;
  if (id.empty())
    return found;
  std::lock_guard lock(registryMutex());
  const auto &map = registryMap();
  const auto it = map.find(id);
  if (it == map.end())
    return found;
  for (const auto &cell : it->second | std::views::reverse)
    if (cell->where.load(std::memory_order_acquire)) {
      found._cell = cell;
      break;
    }
  return found;
}

void add(std::shared_ptr<const PhObjectCell> cell) {
  const std::string &id = cell->id();
  if (id.empty())
    return;
  std::lock_guard lock(registryMutex());
  registryMap()[id].push_back(std::move(cell));
}

void remove(const PhObjectCell &cell) {
  const std::string &id = cell.id();
  if (id.empty())
    return;
  std::lock_guard lock(registryMutex());
  auto &map = registryMap();
  const auto it = map.find(id);
  if (it == map.end())
    return;
  std::erase_if(it->second, [&](const auto &c) { return c.get() == &cell; });
  if (it->second.empty())
    map.erase(it);
}

} // namespace PhObjectRegistry
