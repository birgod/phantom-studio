#pragma once

#include "codec/3d/Ph3dCodec.hpp"
#include "PhUsdFrame.hpp"

#include <optional>
#include <vector>

#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/timeCode.h>

// Cameras and lights, both looking along -Z of their prim.

// None of a camera that sees without perspective, which has no field of view.
std::optional<Ph3dDecodeCamera> phUsdCamera(const pxr::UsdPrim &prim,
                                            pxr::UsdTimeCode time,
                                            const PhUsdFrame &frame);

// The nearest light the engine has: what shines from a surface shines from its
// middle, as bright from afar. None of the kinds nothing stands for (a dome, a
// glowing mesh).
std::optional<Ph3dDecodeLight> phUsdLight(const pxr::UsdPrim &prim,
                                          pxr::UsdTimeCode time,
                                          const PhUsdFrame &frame);

// When the file says anything of how wide a camera sees, in the stage's time
// codes; fewer than two when that stays.
std::vector<double> phUsdLensSamples(const pxr::UsdPrim &prim);

// Whether anything else that is read of a camera or a light here changes.
bool phUsdOpticsMove(const pxr::UsdPrim &prim);
