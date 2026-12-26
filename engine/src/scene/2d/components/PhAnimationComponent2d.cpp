#include "scene/2d/components/PhAnimationComponent2d.hpp"

PhAnimationComponent2d::PhAnimationComponent2d() { setName("Animation"); }
PhAnimationComponent2d::~PhAnimationComponent2d() = default;

PH_REGISTRATION {
  PhType<PhAnimationComponent2d> type("AnimationComponent2d");
  type.module("Scene2d").constructor<>().base<PhComponent2d>();
  phRegisterAnimationHost(type);
}
