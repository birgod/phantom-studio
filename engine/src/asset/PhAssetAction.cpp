#include "asset/PhAssetAction.hpp"

#include "asset/PhAssetTypeDesc.hpp"
#include <reflection/PhMethodInfo.hpp>
#include <reflection/PhTypeChain.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/PhResource.hpp>

#include <algorithm>

std::vector<PhAssetAction>
PhAssetActions::forType(const std::string &typeName) {
  std::vector<PhAssetAction> actions;
  // Nearest-first walk, so an override on a derived type shadows the base's
  // declaration of the same method instead of listing it twice.
  PhTypeChain::walk(typeName, [&actions](PhTypeInfo *type) {
    for (size_t i = 0; i < type->getMethodCount(); ++i) {
      const PhMethodInfo *method = type->getMethodAt(i);
      if (!method || !method->hasMetadata("assetAction"))
        continue;
      const std::string name = method->getName();
      if (std::ranges::any_of(actions, [&name](const PhAssetAction &existing) {
            return existing.methodName == name;
          }))
        continue;

      PhAssetAction action;
      action.methodName = name;
      action.label = method->getMetadata("assetAction").toString();
      action.typeName = type->getName();
      action.parameterCount = method->getParameterCount();
      if (method->hasMetadata("assetActionWhen"))
        action.condition = method->getMetadata("assetActionWhen").toString();
      if (method->hasMetadata("procedureStep"))
        action.step = method->getMetadata("procedureStep").toString();
      actions.push_back(std::move(action));
    }
    return false; // visit the whole chain
  });
  return actions;
}

bool PhAssetActions::isEnabled(const PhAssetAction &action,
                               const PhAsset &asset) {
  if (action.condition.empty())
    return true;
  if (action.condition == "sourceBacked")
    return asset.mode != PhAssetMode::Internal && !asset.source.empty();
  if (action.condition == "internal")
    return asset.mode == PhAssetMode::Internal;
  if (action.condition == "container")
    return PhAssetTypes::describe(asset.typeName).isContainer;
  // An unknown condition is a declaration bug, not a reason to hide the verb.
  return true;
}

std::vector<PhAssetAction> PhAssetActions::forAsset(const PhAsset &asset) {
  std::vector<PhAssetAction> actions = forType(asset.typeName);
  std::erase_if(actions, [&asset](const PhAssetAction &action) {
    return !isEnabled(action, asset);
  });
  return actions;
}

bool PhAssetActions::invoke(const PhAssetAction &action, PhResource &target) {
  PhTypeInfo *type = target.getTypeInfo();
  if (!type)
    return false;

  const PhMethodInfo *method = nullptr;
  PhTypeChain::walk(type, [&](PhTypeInfo *candidate) {
    for (size_t i = 0; i < candidate->getMethodCount(); ++i)
      if (const PhMethodInfo *m = candidate->getMethodAt(i);
          m && m->getName() == action.methodName) {
        method = m;
        return true;
      }
    return false;
  });
  if (!method || method->getParameterCount() != 0)
    return false;

  void *self = PhTypeChain::upcast(
      type, PhTypeRegistry::getTypeByName(action.typeName), &target);
  if (!self)
    self = &target;
  return method->tryCall(self, {}).success;
}
