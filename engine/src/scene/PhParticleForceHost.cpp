#include "scene/PhParticleForceHost.hpp"

#include <mutex>
#include <ranges>
#include <utility>

namespace {

// Scenes run on threads of their own.
struct Roll {
  std::mutex mutex;
  std::vector<std::pair<const PhScene *, PhComponent *>> forces;
};
Roll &roll() {
  static Roll roll;
  return roll;
}

} // namespace

void PhParticleForceRoll::enter(const PhScene *scene, PhComponent *force) {
  leave(force);
  const std::lock_guard lock(roll().mutex);
  roll().forces.emplace_back(scene, force);
}

void PhParticleForceRoll::leave(PhComponent *force) {
  const std::lock_guard lock(roll().mutex);
  std::erase_if(roll().forces,
                [force](const auto &entry) { return entry.second == force; });
}

std::vector<PhComponent *> PhParticleForceRoll::of(const PhScene *scene) {
  std::vector<PhComponent *> found;
  const std::lock_guard lock(roll().mutex);
  for (const auto &[in, force] : roll().forces)
    if (in == scene)
      found.push_back(force);
  return found;
}
