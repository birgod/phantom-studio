#pragma once

#include <vector>

#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/timeCode.h>

// Where the copies of one thing stand, as transforms from its own space, and
// the colour of each; no colours when they have none of their own.
struct PhUsdSpread {
  std::vector<pxr::GfMatrix4d> places;
  std::vector<pxr::GfVec3f> colors;
};

// What a UsdGeomPointInstancer puts about and where: each prototype it has a
// copy of, in the instancer's space. Without the transform the prototype's root
// has of its own, which comes before them.
struct PhUsdScattered {
  pxr::UsdPrim prototype;
  PhUsdSpread spread;
};
std::vector<PhUsdScattered> phUsdScatter(const pxr::UsdPrim &instancer,
                                         pxr::UsdTimeCode time);
bool phUsdScatterMoves(const pxr::UsdPrim &instancer);

// The copies of what stands at `at` in each of `outer`: `inner`, once for every
// one of them. False when there were more than the engine draws, and the rest
// is left out.
bool phUsdNest(const PhUsdSpread &inner, const pxr::GfMatrix4d &at,
               const PhUsdSpread &outer, PhUsdSpread &out);
