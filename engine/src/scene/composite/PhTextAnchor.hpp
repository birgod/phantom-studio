#pragma once

#include "core/PhRef.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <optional>
#include <string_view>

class PhLayer;
class PhObject;
class PhTextLayerComponent;

// Has a text begin where it did while it is edited. Its layer is as large as
// what is written, around its pivot, so that a longer one would reach out to
// both sides: here it stays on the side it is aligned to, and has its first
// line where that was.
//
// For that the layer goes elsewhere, with its pivot where that is in the
// middle. It keeps its place, and has its pivot elsewhere, where that is not so
// or where the place is no single one: something moves it (phIsDriven), or
// there are layers on it. Then it turns about where it did.
//
// Only for edits a person makes: what sets a text as it plays leaves the layer.
class PH_API PhTextAnchor {
public:
  // Whether an edit of that may have a text be of another size, and it still
  // begins on the same side.
  static bool isFor(const PhObject &object, std::string_view property);

  // Before that is edited. Nothing where the layer is to stay as it is: a
  // layout has it somewhere, it is locked, the text goes along a path, or what
  // is edited is animated, or is by this edit (PhCommandFollower).
  static std::optional<PhTextAnchor> hold(PhObject &object,
                                          std::string_view property);

  struct Change {
    PhLayer *layer;
    const char *property;
    PhVariant before; // when it was held
    PhVariant now;
  };
  // After an edit, as often as there is one: has the layer where it belongs.
  // Nothing once that is gone.
  std::optional<Change> keep();

private:
  PhTextAnchor(PhTextLayerComponent &text, bool movesPivot);

  PhRef<PhTextLayerComponent> _text;
  bool _movesPivot;
  // As they were then; the scale and the turn are the layer's own, where others
  // are shown (PhPreviewValues).
  PhVector2f _beginning;
  PhVector2f _size;
  PhVector2f _pivot;
  PhVector2f _position;
  PhVector2f _scale;
  float _rotation;
};
