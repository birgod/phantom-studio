#pragma once

#include <render/PhShotRenderer.hpp>

#include <map>
#include <string>

struct PhSceneShot;
namespace ccl {
class Scene;
}

// Puts all of `shot` into the empty `scene`, in the same axes and units. What
// Cycles cannot show is added to `leftOut`.
void phFillCyclesScene(const PhSceneShot &shot, const PhShotQuality &quality,
                       bool onGpu, ccl::Scene &scene,
                       std::map<std::string, int> &leftOut);
