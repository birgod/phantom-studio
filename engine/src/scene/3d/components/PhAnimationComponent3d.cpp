#include "scene/3d/components/PhAnimationComponent3d.hpp"

PhAnimationComponent3d::PhAnimationComponent3d() { setName("Animation"); }
PhAnimationComponent3d::~PhAnimationComponent3d() = default;

PH_REGISTRATION {
  PhType<PhAnimationComponent3d> type("AnimationComponent3d");
  type.module("Scene3d").constructor<>().base<PhComponent3d>();
  phRegisterAnimationHost(type);
}
