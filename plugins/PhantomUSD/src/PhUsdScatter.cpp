#include "PhUsdScatter.hpp"

#include "render/PhMeshCopySettings.hpp"

#include <algorithm>
#include <cstddef>

#include <pxr/base/vt/array.h>
#include <pxr/usd/usdGeom/pointInstancer.h>
#include <pxr/usd/usdGeom/primvarsAPI.h>
#include <pxr/usd/usdGeom/tokens.h>

using namespace pxr;

std::vector<PhUsdScattered> phUsdScatter(const UsdPrim &prim,
                                         UsdTimeCode time) {
  const UsdGeomPointInstancer instancer(prim);
  SdfPathVector prototypes;
  instancer.GetPrototypesRel().GetForwardedTargets(&prototypes);
  std::vector<PhUsdScattered> scattered(prototypes.size());
  for (size_t i = 0; i < prototypes.size(); ++i)
    scattered[i].prototype = prim.GetStage()->GetPrimAtPath(prototypes[i]);

  VtIntArray which;
  VtMatrix4dArray places;
  if (instancer.GetProtoIndicesAttr().Get(&which, time) &&
      instancer.ComputeInstanceTransformsAtTime(
          &places, time, time, UsdGeomPointInstancer::ExcludeProtoXform,
          UsdGeomPointInstancer::IgnoreMask)) {
    const std::vector<bool> shown = instancer.ComputeMaskAtTime(time);
    VtVec3fArray colors;
    if (const UsdGeomPrimvar color = UsdGeomPrimvarsAPI(prim).GetPrimvar(
            UsdGeomTokens->primvarsDisplayColor);
        color && color.GetInterpolation() != UsdGeomTokens->constant)
      color.ComputeFlattened(&colors, time);
    const bool colored = colors.size() == which.size();
    for (size_t i = 0; i < std::min(which.size(), places.size()); ++i) {
      if ((!shown.empty() && !shown[i]) || which[i] < 0 ||
          static_cast<size_t>(which[i]) >= scattered.size())
        continue;
      PhUsdSpread &spread = scattered[which[i]].spread;
      spread.places.push_back(places[i]);
      if (colored)
        spread.colors.push_back(colors[i]);
    }
  }
  std::erase_if(scattered, [](const PhUsdScattered &each) {
    return !each.prototype || each.spread.places.empty();
  });
  return scattered;
}

bool phUsdScatterMoves(const UsdPrim &prim) {
  const UsdGeomPointInstancer instancer(prim);
  return instancer.GetPositionsAttr().ValueMightBeTimeVarying() ||
         instancer.GetOrientationsAttr().ValueMightBeTimeVarying() ||
         instancer.GetScalesAttr().ValueMightBeTimeVarying() ||
         instancer.GetProtoIndicesAttr().ValueMightBeTimeVarying() ||
         instancer.GetInvisibleIdsAttr().ValueMightBeTimeVarying();
}

bool phUsdNest(const PhUsdSpread &inner, const GfMatrix4d &at,
               const PhUsdSpread &outer, PhUsdSpread &out) {
  constexpr size_t kMost = PhMeshCopySettings::MostCopies;
  const size_t all = inner.places.size() * outer.places.size();
  const size_t count = std::min(all, kMost);
  out.places.reserve(count);
  for (size_t o = 0; o < outer.places.size(); ++o) {
    const GfMatrix4d stands = at * outer.places[o];
    for (size_t i = 0; i < inner.places.size(); ++i) {
      if (out.places.size() == count)
        return count == all;
      out.places.push_back(inner.places[i] * stands);
      // The nearer has the say.
      if (!inner.colors.empty())
        out.colors.push_back(inner.colors[i]);
      else if (!outer.colors.empty())
        out.colors.push_back(outer.colors[o]);
    }
  }
  return true;
}
