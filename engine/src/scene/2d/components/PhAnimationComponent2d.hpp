#pragma once

#include "reflection/PhApi.hpp"
#include "scene/2d/PhComponent2d.hpp"
#include "scene/PhAnimationHost.hpp"

// Animation clips played on a node of a 2D scene (PhAnimationHost).
class PH_API PhAnimationComponent2d : public PhAnimationHostOf<PhComponent2d> {
public:
  PhAnimationComponent2d();
  ~PhAnimationComponent2d() override;
};
