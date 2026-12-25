#pragma once

#include "reflection/PhReflection.hpp"
#include "render/PhFalloff.hpp"
#include "scene/PhSceneMeta.hpp"

// What there is to a falloff besides its area and how soft it is, on the type
// of a component that has one: T::falloff(), T::setFalloffCurve() and
// T::isLinear(), whether it goes along an axis now. The curve is shown while
// the property `shownWhen` is true, always for none.
template <typename T>
void phRegisterFalloff(PhType<T> &type, const char *shownWhen = nullptr) {
  auto &&curve = type.property(
      "falloffCurve", [](const T &t) { return t.falloff().falloffCurve; },
      [](T &t, const PhAnimationChannel &curve) { t.setFalloffCurve(curve); });
  if (shownWhen)
    curve.meta(PhMeta::EditorVisibleWhen, shownWhen);
  curve.meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Description,
            "How it grows over the way the falloff takes: time 0 is the edge "
            "of its area, 1 where the way ends. With a falloff of 1 that is "
            "all of the area. No keys is softly at both ends.");
  type.readOnlyProperty("isLinear", [](const T &t) { return t.isLinear(); })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .property(
          "direction", [](const T &t) { return t.falloff().direction; },
          [](T &t, PhFalloffAxis direction) {
            t.change(&PhFalloff::direction, direction, "direction");
          })
      .meta(PhMeta::EditorVisibleWhen, "isLinear")
      .meta(PhMeta::Description,
            "The axis of its own along which there is more and more of it.");
}
