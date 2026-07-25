#include "PhTransform.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhTransformf>("PhTransformf")
      .module("Phantom.Math")
      .constructor<>()
      .constructor<const PhVector3f &, const PhQuaternionf &,
                   const PhVector3f &>()
      .property("position", &PhTransformf::position, &PhTransformf::setPosition)
      .property_meta(PhMeta::Decimals, 3)
      .property_meta(PhMeta::Step, 0.1f)
      .property("rotation", &PhTransformf::rotation, &PhTransformf::setRotation)
      .property_meta(PhMeta::Decimals, 2)
      .property_meta(PhMeta::Step, 1.0f)
      .property(
          "scale", &PhTransformf::scale,
          PhOverload<void(const PhVector3f &)>::of(&PhTransformf::setScale))
      .property_meta(PhMeta::Decimals, 3)
      .property_meta(PhMeta::Step, 0.01f)
      .method("translate", &PhTransformf::translate)
      .method("rotate", &PhTransformf::rotate)
      .method("forward", &PhTransformf::forward)
      .method("right", &PhTransformf::right)
      .method("up", &PhTransformf::up)
      .method("worldPosition", &PhTransformf::worldPosition)
      .method("inverse", &PhTransformf::inverse)
      .method("lerp", &PhTransformf::lerp);
}
