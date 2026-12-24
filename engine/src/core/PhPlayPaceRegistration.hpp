#pragma once

#include "core/PhObjectMeta.hpp"
#include "core/PhPlayPace.hpp"
#include "reflection/PhReflection.hpp"

// The pace of a player's owner (PhPaced). `visibleWhen` names the property that
// has to be true for them to be shown; empty shows them always.
template <typename C>
void phRegisterPace(PhType<C> &type, const char *visibleWhen = "") {
  const auto shown = [visibleWhen](auto &&property) {
    if (*visibleWhen)
      property.meta(PhMeta::EditorVisibleWhen, visibleWhen);
  };
  shown(type.property("rate", &C::rate, &C::setRate)
            .meta(PhMeta::Description,
                  "How fast: 2 is twice as fast, 0 stands still.")
            .meta(PhMeta::Min, 0.0)
            .meta(PhMeta::Max, 8.0)
            .meta(PhMeta::Step, 0.01));
  shown(type.property("keepPitch", &C::keepPitch, &C::setKeepPitch)
            .meta(PhMeta::Description,
                  "Another speed leaves the pitch as it was recorded. Without "
                  "it, faster is higher."));
  type.readOnlyProperty("loopLength", &C::loopLength)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "How long one lap is, in seconds.");
  shown(type.property("tempo", &C::tempo, &C::setTempo)
            .meta(PhMeta::Widget, "tempo")
            .meta(PhMeta::WidgetSource, "loopLength")
            .meta(PhMeta::Description,
                  "How many beats a minute it was recorded at. It then goes as "
                  "fast as the music. 0 has nothing to do with it.")
            .meta(PhMeta::Unit, "bpm")
            .meta(PhMeta::Min, 0.0)
            .meta(PhMeta::Step, 1.0));
  shown(type.property("loopStart", &C::loopStart, &C::setLoopStart)
            .meta(PhMeta::Description,
                  "Where it goes back to when it loops. What is before it is "
                  "played once.")
            .meta(PhMeta::Unit, "s")
            .meta(PhMeta::Min, 0.0)
            .meta(PhMeta::Step, 0.01));
  shown(type.property("loopEnd", &C::loopEnd, &C::setLoopEnd)
            .meta(PhMeta::Description,
                  "Where it ends, looping or not. 0 is the end of the file.")
            .meta(PhMeta::Unit, "s")
            .meta(PhMeta::Min, 0.0)
            .meta(PhMeta::Step, 0.01));
}
