#include "PhTransform.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhTransformf>("PhTransformf")
      .constructor<>()
      .constructor<const PhVector3f &, const PhQuaternionf &,
                   const PhVector3f &>()
      .property("position", &PhTransformf::position, &PhTransformf::setPosition)
          .meta("decimals", PhVariant(3))
          .meta("step", PhVariant(0.1f))
      .property("rotation", &PhTransformf::rotation, &PhTransformf::setRotation)
          .meta("decimals", PhVariant(2))
          .meta("step", PhVariant(1.0f))
      .property("scale", &PhTransformf::scale,
                PhOverload<void(const PhVector3f &)>::of(&PhTransformf::setScale))
          .meta("decimals", PhVariant(3))
          .meta("step", PhVariant(0.01f))
      .method("translate", &PhTransformf::translate)
      .method("rotate", &PhTransformf::rotate)
      .method("forward", &PhTransformf::forward)
      .method("right", &PhTransformf::right)
      .method("up", &PhTransformf::up)
      .method("worldPosition", &PhTransformf::worldPosition)
      .method("inverse", &PhTransformf::inverse)
      .method("lerp", &PhTransformf::lerp);
}
