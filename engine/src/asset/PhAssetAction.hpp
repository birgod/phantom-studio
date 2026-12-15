#pragma once

#include "asset/PhAsset.hpp"
#include <reflection/PhApi.hpp>

#include <string>
#include <vector>

class PhResource;

// A verb an asset offers, declared on the reflected type rather than registered
// anywhere:
//
//   PhType<PhMyResource>("MyResource")
//       .method("reimport", &PhMyResource::reimport)
//           .meta(PhMeta::AssetAction, "Reimport")
//           .meta(PhMeta::AssetActionWhen, "sourceBacked");
//
// Methods declared on a base type appear for every subclass, so writing
// PhResource::reimport once gives every resource the action. The same reflected
// methods are what PhToolCatalog exposes as `object_call`, so an AI agent gets
// the identical verb set with no extra work.
//
// Actions with parameters are listed too: the caller builds an argument form
// from the reflected parameters before invoking.
struct PH_API PhAssetAction {
  std::string methodName; // reflected method to invoke
  std::string label;      // type_meta value, shown in menus
  std::string typeName;   // type declaring it (for grouping/debugging)
  size_t parameterCount = 0;
  // type_meta("assetActionWhen"): "sourceBacked" | "container" | "internal".
  // Empty means always enabled.
  std::string condition;
  // PhMeta::ProcedureStep: the step of a procedure it belongs to, if any.
  std::string step;
};

class PH_API PhAssetActions {
public:
  // Actions declared by the asset's type and its bases, nearest first.
  static std::vector<PhAssetAction> forType(const std::string &typeName);

  // Same, filtered to the actions whose condition holds for this asset.
  static std::vector<PhAssetAction> forAsset(const PhAsset &asset);

  // Whether an action's declared condition holds for this asset.
  static bool isEnabled(const PhAssetAction &action, const PhAsset &asset);

  // Invoke `action` on `target` (the opened resource). Returns false when the
  // method is missing or the call throws.
  static bool invoke(const PhAssetAction &action, PhResource &target);
};
