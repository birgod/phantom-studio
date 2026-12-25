#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhPathEdits.hpp"
#include "core/PhRef.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/components/PhLayerModifierComponent.hpp"
#include "scene/composite/components/PhTextAnimatorLayerComponent.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>

// Has the PhTextLayerComponent it is beside run along the outline of a Shape on
// another layer, as it is made there by its modifiers, whether that is seen or
// not. Each letter stands on it with the middle of its foot, and what a Text
// Animator does to it is done from there. The layer keeps the size the text has
// in straight lines.
class PH_API PhTextPathLayerComponent : public PhLayerModifierComponent {
public:
  PhTextPathLayerComponent();

  // The layer of that Shape. None is the first one right under this layer.
  void setPath(PhRef<PhLayer> layer);
  PhRef<PhLayer> path() const { return _path; }
  // From its end to its beginning, and so on its other side.
  bool reversed() const { return _reversed; }
  void setReversed(bool reversed) { change(_reversed, reversed, "reversed"); }
  // Turned as the path is there, or as upright as the layer.
  bool perpendicular() const { return _perpendicular; }
  void setPerpendicular(bool turned) {
    change(_perpendicular, turned, "perpendicular");
  }
  // Each line from the one margin to the other, its letters further apart.
  bool justified() const { return _justified; }
  void setJustified(bool justified) {
    change(_justified, justified, "justified");
  }
  // Pixels of the text's layer from the beginning of the path to where the text
  // may begin, and from its end to where it may end: less than 0 is before it.
  // Which of them it goes by is how the text is aligned.
  float startMargin() const { return _startMargin; }
  void setStartMargin(float pixels) {
    change(_startMargin, pixels, "startMargin");
  }
  float endMargin() const { return _endMargin; }
  void setEndMargin(float pixels) { change(_endMargin, pixels, "endMargin"); }
  // Further along it, as a part of its length: 1 is once around.
  float offset() const { return _offset; }
  void setOffset(float by) { change(_offset, by, "offset"); }
  // Pixels from the path to the feet of the letters.
  float distance() const { return _distance; }
  void setDistance(float pixels) { change(_distance, pixels, "distance"); }

  PhDiagnostic status() const { return _status.get(); }

  void lookAround() override;

  // Whether there is a path to run along.
  bool leads() const { return _along.length() > 0.0f; }
  // The id of the layer the path is on, where that is not in the layer of the
  // text and so does not go where that does.
  const std::string &carrierId() const { return _carrierId; }
  // Puts the letters of the text on it. `corner`: where their (0, 0) is from
  // the pivot of the layer.
  void lead(std::span<PhTextAnimatorLayerComponent::Letter> letters,
            const PhTextAnimatorLayerComponent::Text &text,
            const PhVector2f &corner) const;

private:
  const PhLayer *pathLayer() const;

  PhRef<PhLayer> _path;
  bool _reversed = false, _perpendicular = true, _justified = false;
  float _startMargin = 0.0f, _endMargin = 0.0f;
  float _offset = 0.0f, _distance = 0.0f;

  // The path in pixels from the pivot of the text's layer, and what of it is.
  PhPathEdits::Along _along;
  uint64_t _outline = 0; // PhShapeLayerComponent::bringUpToDate
  std::optional<PhVectorTransform> _places;
  PhVector2f _pivot{0.0f, 0.0f};
  std::string _carrierId;
  PhStatus _status;
};
