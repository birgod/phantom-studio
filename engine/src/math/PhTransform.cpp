#include "math/PhTransform.hpp"

#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhTransformf>("Transformf")
      .module("Math")
      .constructor<>()
      .constructor<const PhVector3f &, const PhQuaternionf &,
                   const PhVector3f &>()
      .property("position", &PhTransformf::position, &PhTransformf::setPosition)
      .meta(PhMeta::Decimals, 3)
      .meta(PhMeta::Step, 0.01f)
      .property("rotation", &PhTransformf::rotation, &PhTransformf::setRotation)
      .meta(PhMeta::Decimals, 2)
      .meta(PhMeta::Step, 0.1f)
      .property("scale", &PhTransformf::scale,
                [](PhTransformf &transform, const PhVector3f &scale) {
                  transform.setScale(scale);
                })
      .meta(PhMeta::Decimals, 3)
      .meta(PhMeta::Step, 0.01f)
      .method("translate", &PhTransformf::translate)
      .method("rotate", &PhTransformf::rotate)
      .method("forward", &PhTransformf::forward)
      .method("right", &PhTransformf::right)
      .method("up", &PhTransformf::up)
      .method("worldPosition", &PhTransformf::worldPosition)
      .method("inverse", &PhTransformf::inverse)
      .method("lerp", &PhTransformf::lerp);
}
