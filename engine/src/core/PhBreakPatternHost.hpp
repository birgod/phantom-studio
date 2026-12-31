#pragma once

#include "core/PhBreakPattern.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>

// The settings of how a thing breaks, the same wherever there are some. T has
// a pattern(), and a changePattern() that takes a member of it, the value and
// the name of the property.
template <typename T> void phRegisterBreakPattern(PhType<T> &type) {
  using P = PhBreakPattern;
  type.property(
          "pattern", [](const T &at) { return at.pattern().kind; },
          [](T &at, PhBreakKind kind) {
            at.changePattern(&P::kind, kind, "pattern");
          })
      .meta(PhMeta::Description,
            "Lumps of about one size; small ones where it was hit and larger "
            "ones further away; a pane with cracks away from where it was hit "
            "and rings about it; splinters along the grain; or bricks in rows.")
      .readOnlyProperty("isHit",
                        [](const T &at) { return at.pattern().isHit(); })
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .readOnlyProperty("isCounted",
                        [](const T &at) { return at.pattern().isCounted(); })
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .property(
          "center", [](const T &at) { return at.pattern().center; },
          [](T &at, const PhVector3f &place) {
            at.changePattern(&P::center, place, "center");
          })
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::EditorVisibleWhen, "isHit")
      .meta(PhMeta::Description, "Where it was hit, in the space of the mesh.")
      .property(
          "focus", [](const T &at) { return at.pattern().focus; },
          [](T &at, float share) {
            at.changePattern(&P::focus, std::clamp(share, 0.0f, 1.0f), "focus");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::EditorVisibleWhen, "isHit")
      .meta(PhMeta::Description, "How much smaller the pieces there are.")
      .property(
          "grain", [](const T &at) { return at.pattern().grain; },
          [](T &at, const PhVector3f &way) {
            at.changePattern(&P::grain, way, "grain");
          })
      .meta(PhMeta::EditorVisibleWhen, "pattern")
      .meta(PhMeta::EditorVisibleEquals, "Wood")
      .meta(PhMeta::Description, "Which way it runs, in the mesh's space.")
      .property(
          "longer", [](const T &at) { return at.pattern().longer; },
          [](T &at, float times) {
            at.changePattern(&P::longer, std::clamp(times, 1.0f, 100.0f),
                             "longer");
          })
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 100)
      .meta(PhMeta::Step, 0.5)
      .meta(PhMeta::EditorVisibleWhen, "pattern")
      .meta(PhMeta::EditorVisibleEquals, "Wood")
      .meta(PhMeta::Description,
            "How many times as long as they are wide the splinters are.")
      .property(
          "brick", [](const T &at) { return at.pattern().brick; },
          [](T &at, const PhVector3f &size) {
            at.changePattern(&P::brick,
                             PhVector3f(std::max(size.x(), 0.001f),
                                        std::max(size.y(), 0.001f),
                                        std::max(size.z(), 0.001f)),
                             "brick");
          })
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::EditorVisibleWhen, "pattern")
      .meta(PhMeta::EditorVisibleEquals, "Bricks")
      .meta(PhMeta::Description,
            "How long, high and deep each is, about: as many as fit fill it.")
      .property(
          "count", [](const T &at) { return at.pattern().count; },
          [](T &at, int count) {
            at.changePattern(&P::count, std::clamp(count, 1, T::MostPieces),
                             "count");
          })
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, T::MostPieces)
      .meta(PhMeta::EditorVisibleWhen, "isCounted")
      .meta(PhMeta::Description,
            "How many pieces, about: one that would be in two parts is two.")
      .property(
          "seed", [](const T &at) { return at.pattern().seed; },
          [](T &at, int seed) { at.changePattern(&P::seed, seed, "seed"); })
      .meta(PhMeta::EditorVisibleWhen, "isCounted")
      .meta(PhMeta::Description, "Another number breaks it another way.")
      .property("gap", &T::gap, &T::setGap)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.001)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How wide the cracks between them are.")
      .property("rough", &T::rough, &T::setRough)
      .meta(PhMeta::Label, "Roughness")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.001)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How far the faces inside bulge in and out, as stone or wood does. "
            "It takes many more triangles; 0 leaves them flat.");
}
