#include "scene/composite/components/PhTextPathLayerComponent.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/components/PhShapeLayerComponent.hpp"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

using TextPath = PhTextPathLayerComponent;

namespace {

PhShapeLayerComponent *shapeOn(const PhLayer &layer) {
  return layer.getEnabledComponent<PhShapeLayerComponent>();
}

// From the pivot of a layer to that of one it is in, whose own places do not
// matter.
PhVectorTransform upTo(const PhLayer *layer, const PhLayer *above) {
  PhVectorTransform places = PhVectorTransforms::kIdentity;
  for (; layer && layer != above; layer = layer->parent())
    places = PhVectorTransforms::joined(
        places, PhVectorTransforms::placing({0.0f, 0.0f}, layer->position(),
                                            layer->rotation(), layer->scale()));
  return places;
}

// From the pivot of one layer to that of another. By what is around both only,
// so that nothing changes while all of it moves.
std::optional<PhVectorTransform> between(const PhLayer &from,
                                         const PhLayer &to) {
  std::vector<const PhLayer *> around;
  for (const PhLayer *layer = &to; layer; layer = layer->parent())
    around.push_back(layer);
  for (const PhLayer *layer = &from; layer; layer = layer->parent())
    if (std::ranges::find(around, layer) != around.end()) {
      const auto back = PhVectorTransforms::inverted(upTo(&to, layer));
      if (!back)
        return std::nullopt;
      return PhVectorTransforms::joined(upTo(&from, layer), *back);
    }
  return std::nullopt;
}

} // namespace

TextPath::PhTextPathLayerComponent() { _status.setOwner(this); }

void TextPath::setPath(PhRef<PhLayer> layer) {
  if (_path.get() == layer.get())
    return;
  _path = std::move(layer);
  touch();
  notifyPropertyChanged("path");
}

const PhLayer *TextPath::pathLayer() const {
  if (const PhLayer *said = _path.get())
    return shapeOn(*said) ? said : nullptr;
  if (const PhLayer *own = layer())
    for (size_t i = 0; i < own->childCount(); ++i)
      if (const PhLayer *child = own->getChild(i); child && shapeOn(*child))
        return child;
  return nullptr;
}

void TextPath::lookAround() {
  const PhLayer *own = layer(), *on = own ? pathLayer() : nullptr;
  uint64_t outline = 0;
  std::optional<PhVectorTransform> places;
  if (on) {
    outline = shapeOn(*on)->bringUpToDate();
    places = between(*on, *own);
    if (places)
      places = PhVectorTransforms::joined({1.0f, 0.0f, 0.0f, 1.0f,
                                           -on->pivot().x() * on->size().x(),
                                           -on->pivot().y() * on->size().y()},
                                          *places);
  }
  const PhLayer *above = on;
  while (above && above != own)
    above = above->parent();
  _carrierId = on && !above ? on->id() : std::string();
  if (own && own->pivot() != _pivot) {
    _pivot = own->pivot();
    touch();
  }
  if (outline != _outline || places != _places) {
    _outline = outline;
    _places = places;
    PhVectorPath path;
    if (places)
      PhPathEdits::append(path, shapeOn(*on)->madePath(), *places);
    _along = PhPathEdits::Along(path);
    touch();
  }
  if (!on)
    _status.report(PhDiagnostic::info(
        "Choose a layer with a Shape, or add one right under this layer, for "
        "the text to run along."));
  else if (!leads())
    _status.report(PhDiagnostic::info("The path has no length."));
  else
    _status.report(PhDiagnostic::ok(
        "Along " + on->name() +
        (_carrierId.empty() ? "." : ". The text is where that layer is.")));
}

void TextPath::lead(std::span<PhTextAnimatorLayerComponent::Letter> letters,
                    const PhTextAnimatorLayerComponent::Text &text,
                    const PhVector2f &corner) const {
  const std::vector<PhPositionedGlyph> &glyphs = text.layout.glyphs;
  const size_t count = std::min(letters.size(), glyphs.size());
  const float length = _along.length();
  const float width = text.layout.width * text.fontSize;
  const float from = _startMargin, to = length + _endMargin;
  // Where on the path the left side of the straight lines is.
  const float left =
      (text.align == PhTextAlign::Left    ? from
       : text.align == PhTextAlign::Right ? to - width
                                          : (from + to - width) * 0.5f) +
      _offset * length;
  const auto put = [&](PhTextAnimatorLayerComponent::Letter &letter,
                       float far) {
    PhPathEdits::Along::Place place = _along.at(_reversed ? length - far : far);
    if (_reversed)
      place.way = PhVector2f(place.way * -1.0f);
    const PhVector2f up(-place.way.y(), place.way.x());
    const PhVector2f at(place.at - corner + up * _distance);
    const PhVector2f x = _perpendicular ? place.way : PhVector2f(1.0f, 0.0f);
    const PhVectorTransform there = PhVectorTransforms::joined(
        {1.0f, 0.0f, 0.0f, 1.0f, -letter.middle.x(), 0.0f},
        {x.x(), x.y(), -x.y(), x.x(), at.x(), at.y()});
    letter.places = PhVectorTransforms::joined(letter.places, there);
    for (PhVectorTransform &window : letter.windows)
      window = PhVectorTransforms::joined(window, there);
  };
  for (size_t first = 0, end; first < count; first = end) {
    for (end = first; end < count && glyphs[end].line == glyphs[first].line;)
      ++end;
    if (!_justified) {
      for (size_t i = first; i < end; ++i)
        put(letters[i], left + letters[i].middle.x());
      continue;
    }
    // Marks go where their letter does.
    std::vector<size_t> number(end - first, 0);
    for (size_t i = first + 1; i < end; ++i)
      number[i - first] = number[i - first - 1] +
                          (glyphs[i].cluster != glyphs[i - 1].cluster ? 1 : 0);
    const auto half = [&](size_t of) {
      float width = 0.0f;
      for (size_t i = first; i < end; ++i)
        width += number[i - first] == of ? glyphs[i].advance : 0.0f;
      return width * text.fontSize * 0.5f;
    };
    const float begins = letters[first].middle.x() - half(0);
    const float ends = letters[end - 1].middle.x() + half(number.back());
    // All the way around, the last one is as far from the first.
    const bool isAround = _along.isClosed() && to - from >= length;
    const size_t gaps = number.back() + (isAround ? 1 : 0);
    const float wider =
        gaps > 0 ? (to - from - (ends - begins)) / static_cast<float>(gaps)
                 : 0.0f;
    for (size_t i = first; i < end; ++i)
      put(letters[i], from + _offset * length + letters[i].middle.x() - begins +
                          wider * static_cast<float>(number[i - first]));
  }
}

PH_REGISTRATION {
  PhType<TextPath>("TextPathLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::PresetCategory, "Composite")
      .typeMeta(PhMeta::RequiresComponents, "TextLayerComponent")
      .typeMeta(PhMeta::Label, "Text Path")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Description,
                "Has a Text run along the outline of a Shape on another layer. "
                "Move or edit that one and the text goes with it. Hide it, and "
                "the text stays on it.")
      .property("path", &TextPath::path, &TextPath::setPath)
      .meta(PhMeta::Description,
            "The layer with that Shape. None: the first one right under this "
            "layer.")
      .property("offset", &TextPath::offset, &TextPath::setOffset)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "Moves the text along the path: 1 is once around.")
      .property("startMargin", &TextPath::startMargin,
                &TextPath::setStartMargin)
      .meta(PhMeta::Description,
            "In pixels from the beginning of the path. How the text is aligned "
            "says whether it goes by its beginning, its end or its middle.")
      .property("endMargin", &TextPath::endMargin, &TextPath::setEndMargin)
      .meta(PhMeta::Description,
            "In pixels from the end of the path; less than 0 is before it.")
      .property("distance", &TextPath::distance, &TextPath::setDistance)
      .meta(PhMeta::Description,
            "In pixels from the path to the feet of the letters.")
      .property("reversed", &TextPath::reversed, &TextPath::setReversed)
      .meta(PhMeta::Description,
            "Runs the other way, on the other side of the path.")
      .property("perpendicular", &TextPath::perpendicular,
                &TextPath::setPerpendicular)
      .meta(PhMeta::Description, "Turns each letter as the path is there. Off, "
                                 "they stand as the layer does.")
      .property("justified", &TextPath::justified, &TextPath::setJustified)
      .meta(PhMeta::Description,
            "Sets the letters as far apart as there is room for between the "
            "margins.")
      .readOnlyProperty("status", &TextPath::status)
      .meta(PhMeta::Transient);
}
