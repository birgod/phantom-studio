#pragma once

#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/PhAnimationHost.hpp"

// Animation clips played on a node of a 3D scene (PhAnimationHost).
class PH_API PhAnimationComponent3d : public PhAnimationHostOf<PhComponent3d> {
public:
  PhAnimationComponent3d();
  ~PhAnimationComponent3d() override;
};
