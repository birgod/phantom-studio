#include "core/PhObjectAffinity.hpp"

#include "core/PhObject.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"

#include <memory>
#include <mutex>
#include <shared_mutex>

namespace {

// Never destroyed: a subsystem clearing its executor during static
// destruction must not find the lock already gone.
struct Installed {
  std::shared_mutex mutex;
  const void *installer = nullptr;
  std::shared_ptr<const PhAffinityExecutor> executor;
};

Installed &installed() {
  static auto *instance = new Installed;
  return *instance;
}

} // namespace

void phSetAffinityExecutor(const void *installer, PhAffinityExecutor executor) {
  auto next =
      executor ? std::make_shared<const PhAffinityExecutor>(std::move(executor))
               : nullptr;
  std::unique_lock lock(installed().mutex);
  installed().installer = installer;
  installed().executor = std::move(next);
}

void phClearAffinityExecutor(const void *installer) {
  std::unique_lock lock(installed().mutex);
  if (installed().installer != installer)
    return;
  installed().installer = nullptr;
  installed().executor = nullptr;
}

namespace {

void runWhereOwned(const void *affinity, const std::string &id,
                   const std::function<void()> &work) {
  std::shared_ptr<const PhAffinityExecutor> executor;
  {
    // Held only to copy: the work may run for a while, and may itself reach
    // another object.
    std::shared_lock lock(installed().mutex);
    executor = installed().executor;
  }
  if (!executor || !(*executor)(affinity, id, work))
    work();
}

} // namespace

void phRunWhereOwned(const PhObject *object,
                     const std::function<void()> &work) {
  if (!object) {
    work();
    return;
  }
  runWhereOwned(object->getAffinity(), object->getId(), work);
}

void phRunWhereOwned(const PhRef<PhObject> &object,
                     const std::function<void()> &work) {
  if (object.getId().empty()) {
    work();
    return;
  }
  runWhereOwned(object.getAffinity(), object.getId(), work);
}

void phRunWhereOwned(void *instance, const PhTypeInfo *type,
                     const std::function<void()> &work) {
  static const PhTypeInfo *objectType = PhTypeRegistry::getTypeByName("Object");
  const PhObject *object =
      instance && type && objectType
          ? static_cast<const PhObject *>(type->castTo(instance, objectType))
          : nullptr;
  phRunWhereOwned(object, work);
}
