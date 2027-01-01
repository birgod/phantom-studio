#pragma once

#include "reflection/PhReflection.hpp"
#include "resource/3d/PhVolumeMaterialResource.hpp"
#include "scene/3d/PhDrawnVolume3d.hpp"

// The properties every PhDrawnVolume3d has of its look, added where they are to
// stand among the ones of `type`.
template <typename C> void phAddVolumeLook(PhType<C> &type) {
  type.property("material", &C::material, &C::setMaterial)
      .meta(PhMeta::Description,
            "What it looks like: a Volume Material makes a cloud or a fire of "
            "it. Plain smoke without one.")
      .property("opacity", &C::opacity, &C::setOpacity)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.5)
      .meta(PhMeta::Description,
            "How much the smoke hides. It changes the look alone, not how it "
            "moves.")
      .property("tint", &C::tint, &C::setTint)
      .meta(PhMeta::Description, "What multiplies its colour.")
      .property("edgeSoftness", &C::edgeSoftness, &C::setEdgeSoftness)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How far from the sides of the box the smoke begins to thin out. "
            "At 0 it is cut off there.")
      .property("steps", &C::steps, &C::setSteps)
      .meta(PhMeta::Min, 8)
      .meta(PhMeta::Max, 512)
      .meta(PhMeta::Description,
            "How often a pixel looks into the box at most, once a cell being "
            "enough. Fewer are faster and grainy.")
      .property("castShadows", &C::castShadows, &C::setCastShadows)
      .meta(PhMeta::Description,
            "It takes light from what is behind it, other smoke too, for each "
            "light that casts shadows.");
}
