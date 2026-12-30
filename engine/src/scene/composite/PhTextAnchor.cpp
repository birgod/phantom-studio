#include "scene/composite/PhTextAnchor.hpp"

#include "PhEngine.hpp"
#include "animation/PhPreviewValues.hpp"
#include "command/PhCommandFollower.hpp"
#include "command/PhCommandServer.hpp"
#include "core/PhVectorPath.hpp"
#include "reflection/PhVariantCast.hpp"
#include "scene/PhScene.hpp"
#include "scene/composite/PhDrivenProperties.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/components/PhTextLayerComponent.hpp"
#include "scene/composite/components/PhTextPathLayerComponent.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>

namespace {

// What the size of a text goes by. Not which side it is aligned to, nor which
// way its lines go: it begins elsewhere then.
constexpr std::array<std::string_view, 14> kSizing = {
    "text",          "font",          "fontSize",
    "lineSpacing",   "letterSpacing", "wrapLength",
    "wrapAtPhrases", "justified",     "closeUpPunctuation",
    "ruby",          "uprightDigits", "hangingPunctuation",
    "fallbackFont",  "fallbackSize"};

// Less than anyone sees, in pixels.
constexpr float kLeastPx = 1e-3f;

template <typename T>
T ownOf(PhLayer &layer, const char *property, const T &shown) {
  if (!PhPreviewValues::holds(layer, property))
    return shown;
  const auto own =
      PhVariantCast::convert<T>(PhPreviewValues::own(layer, property));
  return own ? *own : shown;
}

// Whether the edit of that makes a key of it, or would make one of where the
// layer is.
bool isKeyedByThis(PhObject &text, std::string_view property, PhLayer &layer) {
  const auto *commands = PhEngine::instance().findSubsystem<PhCommandServer>();
  const auto follower = commands ? commands->follower() : nullptr;
  return follower && (follower->follows(text, property) ||
                      follower->follows(layer, "position"));
}

} // namespace

PhTextAnchor::PhTextAnchor(PhTextLayerComponent &text, bool movesPivot)
    : _text(&text), _movesPivot(movesPivot), _beginning(text.beginning()) {
  PhLayer &layer = *text.layer();
  _size = layer.size();
  _pivot = layer.pivot();
  _position = layer.position();
  _scale = ownOf(layer, "scale", layer.scale());
  _rotation = ownOf(layer, "rotation", layer.rotation());
}

bool PhTextAnchor::isFor(const PhObject &object, std::string_view property) {
  return std::ranges::find(kSizing, property) != kSizing.end() &&
         dynamic_cast<const PhTextLayerComponent *>(&object);
}

std::optional<PhTextAnchor> PhTextAnchor::hold(PhObject &object,
                                               std::string_view property) {
  if (!isFor(object, property))
    return std::nullopt;
  auto &text = dynamic_cast<PhTextLayerComponent &>(object);
  PhLayer *layer = text.layer();
  if (!layer || layer->isPlaced() || isKeyedByThis(text, property, *layer))
    return std::nullopt;
  if (const auto *path = layer->getEnabledComponent<PhTextPathLayerComponent>();
      path && path->leads())
    return std::nullopt;

  const auto all = layer->scene() ? layer->scene()->collectObjects()
                                  : std::vector<PhObject *>();
  if (phIsDriven(text, property, all))
    return std::nullopt;
  const bool isMoved = phIsDriven(*layer, "position", all) ||
                       PhPreviewValues::holds(*layer, "position") ||
                       // Then the size shown is not the one it has.
                       std::ranges::any_of(kSizing, [&](std::string_view each) {
                         return phIsDriven(text, each, all);
                       });
  const bool movesPivot = isMoved || layer->childCount() > 0 ||
                          layer->pivot() != PhVector2f(0.5f, 0.5f);
  if (layer->isPropertyLocked(movesPivot ? "pivot" : "position") ||
      (movesPivot && phIsDriven(*layer, "pivot", all)))
    return std::nullopt;
  return PhTextAnchor(text, movesPivot);
}

std::optional<PhTextAnchor::Change> PhTextAnchor::keep() {
  PhTextLayerComponent *text = _text.get();
  PhLayer *layer = text ? text->layer() : nullptr;
  if (!layer)
    return std::nullopt;
  const auto valueOf = [](const PhVector2f &v) {
    return PhVariant(std::make_shared<PhVector2f>(v));
  };
  const auto from = [&](const PhVector2f &beginning, const PhVector2f &size) {
    return PhVector2f(beginning.x() - _pivot.x() * size.x(),
                      beginning.y() - _pivot.y() * size.y());
  };
  const PhVector2f &size = layer->size();
  // How far it would be from where it was.
  const PhVector2f off(from(text->beginning(), size) - from(_beginning, _size));
  const bool isThere =
      std::abs(off.x()) < kLeastPx && std::abs(off.y()) < kLeastPx;
  if (_movesPivot) {
    PhVector2f pivot = _pivot;
    if (!isThere)
      pivot = {_pivot.x() + off.x() / size.x(),
               _pivot.y() + off.y() / size.y()};
    layer->setPivot(pivot);
    return Change{layer, "pivot", valueOf(_pivot), valueOf(pivot)};
  }
  PhVector2f position = _position;
  if (!isThere)
    position = PhVectorTransforms::moved(
        PhVectorTransforms::placing({0.0f, 0.0f}, _position, _rotation, _scale),
        {-off.x(), -off.y()});
  layer->setPosition(position);
  return Change{layer, "position", valueOf(_position), valueOf(position)};
}
