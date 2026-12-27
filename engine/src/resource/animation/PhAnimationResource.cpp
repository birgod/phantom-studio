#include "resource/animation/PhAnimationResource.hpp"

#include "reflection/PhReflection.hpp"

PhAnimationResource::PhAnimationResource() = default;
PhAnimationResource::~PhAnimationResource() = default;

PH_REGISTRATION {
  PhType<PhAnimationResource>("AnimationResource")
      .module("Resource")
      .base<PhResource>()
      .typeMeta(PhMeta::Category, "Animation")
      .typeMeta(PhMeta::Description,
                "What an Animation can play: an animation clip or a blend "
                "space.");
}
