#include "PhTransform.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhTransformf>("PhTransformf")
      .constructor<>()
      .constructor<const PhVector3f &, const PhQuaternionf &,
                   const PhVector3f &>()
      .property("position", &PhTransformf::position, &PhTransformf::setPosition)
      .property("rotation", &PhTransformf::rotation, &PhTransformf::setRotation)
      .property("scale", &PhTransformf::scale,
                PhOverload<void(const PhVector3f &)>::of(&PhTransformf::setScale))
      .method("translate", &PhTransformf::translate)
      .method("rotate", &PhTransformf::rotate)
      .method("forward", &PhTransformf::forward)
      .method("right", &PhTransformf::right)
      .method("up", &PhTransformf::up)
      .method("worldPosition", &PhTransformf::worldPosition)
      .method("inverse", &PhTransformf::inverse)
      .method("lerp", &PhTransformf::lerp);
}
