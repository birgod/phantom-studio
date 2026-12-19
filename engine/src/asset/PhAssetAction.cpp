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
    for (size_t i = 0; i < type->methodCount(); ++i) {
      const PhMethodInfo *method = type->getMethodAt(i);
      if (!method || !method->hasMetadata("assetAction"))
        continue;
      const std::string name = method->name();
      if (std::ranges::any_of(actions, [&name](const PhAssetAction &existing) {
            return existing.methodName == name;
          }))
        continue;

      PhAssetAction action;
      action.methodName = name;
      action.label = method->getMetadata("assetAction").toString();
      action.typeName = type->name();
      action.parameterCount = method->parameterCount();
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
  PhTypeInfo *type = target.typeInfo();
  if (!type)
    return false;

  void *self = nullptr;
  const PhMethodInfo *method = type->resolveMethod(
      action.methodName, dynamic_cast<void *>(&target), &self);
  return method && method->parameterCount() == 0 &&
         method->tryCall(self, {}).success;
}
