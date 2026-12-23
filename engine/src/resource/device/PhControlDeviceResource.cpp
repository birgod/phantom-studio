#include "resource/device/PhControlDeviceResource.hpp"

#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <mutex>

namespace {

struct Registry {
  std::mutex mutex;
  std::vector<PhControlDeviceResource *> all;
};
Registry &registry() {
  // Never freed: an asset may outlive every static there is.
  static auto *instance = new Registry;
  return *instance;
}

} // namespace

PhControlDeviceResource::PhControlDeviceResource() {
  std::lock_guard lock(registry().mutex);
  registry().all.push_back(this);
}

PhControlDeviceResource::~PhControlDeviceResource() {
  std::lock_guard lock(registry().mutex);
  std::erase(registry().all, this);
}

std::vector<std::shared_ptr<PhControlDeviceResource>>
PhControlDeviceResource::all() {
  std::vector<std::shared_ptr<PhControlDeviceResource>> found;
  std::lock_guard lock(registry().mutex);
  // One on its way out has nobody left to share it with.
  for (PhControlDeviceResource *each : registry().all)
    if (auto shared = each->weak_from_this().lock())
      found.push_back(std::move(shared));
  return found;
}

std::shared_ptr<PhControlDeviceResource>
PhControlDeviceResource::withId(const std::string &id) {
  for (auto &each : all())
    if (each->id() == id)
      return std::move(each);
  return nullptr;
}

PH_REGISTRATION {
  PhType<PhControlDeviceResource>("ControlDeviceResource")
      .module("Resource")
      .base<PhDeviceResource>();
}
