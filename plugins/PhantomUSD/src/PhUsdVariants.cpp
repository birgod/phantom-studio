#include "PhUsdVariants.hpp"

#include "core/PhLog.hpp"

#include <algorithm>
#include <set>
#include <utility>

#include <pxr/usd/usd/editContext.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/primRange.h>
#include <pxr/usd/usd/variantSets.h>

using namespace pxr;

namespace {

// More than anyone reads through: a set dressed with hundreds of props, each
// with its own.
constexpr size_t kMostSets = 100;

struct Found {
  UsdPrim prim;
  std::string set;
  std::string key;
};

std::vector<Found> setsOf(const UsdStageRefPtr &stage) {
  std::vector<Found> found;
  // Not inside an instance, where nothing can be chosen.
  for (const UsdPrim &prim : stage->Traverse())
    if (prim.HasVariantSets())
      for (const std::string &set : prim.GetVariantSets().GetNames())
        found.push_back(
            {prim, set, prim.GetPath().GetString() + "{" + set + "}"});
  return found;
}

} // namespace

std::vector<Ph3dDecodeVariantSet>
phUsdTakeVariants(const UsdStageRefPtr &stage,
                  const std::map<std::string, std::string> &picks) {
  std::vector<Found> found = setsOf(stage);
  std::map<std::string, std::string> authored;
  std::set<std::string> taken;
  // One at a time: a variant brings other sets, and takes some away.
  for (bool more = !picks.empty(); more;) {
    more = false;
    for (const Found &each : found) {
      const auto pick = picks.find(each.key);
      if (pick == picks.end() || !taken.insert(each.key).second)
        continue;
      UsdVariantSet set = each.prim.GetVariantSet(each.set);
      authored[each.key] = set.GetVariantSelection();
      const std::vector<std::string> names = set.GetVariantNames();
      if (std::ranges::find(names, pick->second) == names.end()) {
        PH_LOG_WARN("PhUsdReader: {} has no variant '{}' any more; it is as "
                    "the file says",
                    each.key, pick->second);
        continue;
      }
      if (authored[each.key] == pick->second)
        continue;
      const UsdEditContext session(stage, stage->GetSessionLayer());
      set.SetVariantSelection(pick->second);
      more = true;
      break;
    }
    if (more)
      found = setsOf(stage);
  }

  std::vector<Ph3dDecodeVariantSet> sets;
  std::ranges::stable_sort(found, {}, [](const Found &each) {
    return each.prim.GetPath().GetPathElementCount();
  });
  for (const Found &each : found) {
    const UsdVariantSet set = each.prim.GetVariantSet(each.set);
    Ph3dDecodeVariantSet one;
    one.key = each.key;
    one.name = each.set;
    one.owner = each.prim.GetName().GetString();
    one.options = set.GetVariantNames();
    one.selected = set.GetVariantSelection();
    const auto before = authored.find(each.key);
    one.authored = before == authored.end() ? one.selected : before->second;
    // Nothing to choose.
    if (one.options.empty() ||
        (one.options.size() == 1 && one.options[0] == one.authored))
      continue;
    if (sets.size() == kMostSets) {
      PH_LOG_INFO("PhUsdReader: '{}' has more variant sets than the {} that "
                  "can be chosen from",
                  stage->GetRootLayer()->GetDisplayName(), kMostSets);
      break;
    }
    sets.push_back(std::move(one));
  }
  return sets;
}
