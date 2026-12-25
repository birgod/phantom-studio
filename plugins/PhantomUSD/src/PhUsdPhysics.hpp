#pragma once

#include "codec/3d/Ph3dCodec.hpp"
#include "PhUsdFrame.hpp"

#include <functional>
#include <map>
#include <string>

#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usd/timeCode.h>

// What the reading of the rest of the stage gives it.
struct PhUsdPhysicsSource {
  pxr::UsdStageRefPtr stage;
  std::string filepath; // for the log
  pxr::UsdTimeCode time;
  PhUsdFrame frame;
  // The node a prim is, made where nothing else needed one.
  std::function<int(const pxr::UsdPrim &)> nodeOf;
  // The primitive all of a prim's faces are, still in the stage's space; -1
  // when it has none.
  std::function<int(const pxr::UsdPrim &)> meshOf;
};

// Adds what the stage says of rigid bodies, colliders and joints (UsdPhysics)
// to the result, and to `unread` what of it nothing here stands for.
void phUsdReadPhysics(const PhUsdPhysicsSource &source, Ph3dDecodeResult &out,
                      std::map<std::string, int> &unread);
