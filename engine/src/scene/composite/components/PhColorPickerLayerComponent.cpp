#include "scene/composite/components/PhColorPickerLayerComponent.hpp"

#include "reflection/PhReflection.hpp"
#include "render/PhPanelPainter.hpp"
#include "scene/PhPointerRouting.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <cmath>
#include <map>

namespace {

bool isIn(const PhRectf &rect, const PhVector2f &at) {
  return at.x() >= rect.x() && at.x() < rect.x() + rect.width() &&
         at.y() >= rect.y() && at.y() < rect.y() + rect.height();
}

// How far across and down, 0 to 1, also from beside it.
PhVector2f partOf(const PhRectf &rect, const PhVector2f &at) {
  return {std::clamp((at.x() - rect.x()) / std::max(rect.width(), 1.0f), 0.0f,
                     1.0f),
          std::clamp((at.y() - rect.y()) / std::max(rect.height(), 1.0f), 0.0f,
                     1.0f)};
}

} // namespace

struct PhColorPickerLayerComponent::Impl {
  enum class Part { Square, Hue, Opacity };

  PhColor value{1.0f, 1.0f, 1.0f, 1.0f};
  PhColor initial{1.0f, 1.0f, 1.0f, 1.0f};
  bool opacity = false;
  // Where the marks are. ⚠️ Not worked out from the value each time: a grey has
  // no hue and black has nothing, and the marks would jump as it gets there.
  PhColor::HSV marks{0.0f, 0.0f, 1.0f};
  std::map<int, Part> held;

  void place() {
    const PhColor seen = value.clamp();
    const PhColor::HSV now = seen.toHSV();
    // Where they are is this colour already.
    const PhColor there = PhColor::fromHSV(marks.h, marks.s, marks.v);
    if (std::max({std::abs(there.r - seen.r), std::abs(there.g - seen.g),
                  std::abs(there.b - seen.b)}) < 1e-5f)
      return;
    marks.v = now.v;
    if (now.v > 0.0f)
      marks.s = now.s;
    if (now.v > 0.0f && now.s > 0.0f)
      marks.h = now.h;
  }
};

PhColorPickerLayerComponent::PhColorPickerLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhColorPickerLayerComponent::~PhColorPickerLayerComponent() = default;

PhColor PhColorPickerLayerComponent::value() const { return _impl->value; }
void PhColorPickerLayerComponent::setValue(const PhColor &value) {
  if (_impl->value == value || !std::isfinite(value.r) ||
      !std::isfinite(value.g) || !std::isfinite(value.b) ||
      !std::isfinite(value.a))
    return;
  _impl->value = value;
  _impl->place();
  tell("value", told());
}
PhColor PhColorPickerLayerComponent::initial() const { return _impl->initial; }
void PhColorPickerLayerComponent::setInitial(const PhColor &initial) {
  if (_impl->initial == initial)
    return;
  _impl->initial = initial;
  notifyPropertyChanged("initial");
}
bool PhColorPickerLayerComponent::opacity() const { return _impl->opacity; }
void PhColorPickerLayerComponent::setOpacity(bool opacity) {
  if (_impl->opacity == opacity)
    return;
  _impl->opacity = opacity;
  touch();
  notifyPropertyChanged("opacity");
}

PhVariant PhColorPickerLayerComponent::told() const {
  return PhVariant(std::make_shared<PhColor>(_impl->value));
}

PhColorPickerLayerComponent::Places
PhColorPickerLayerComponent::places(const PhVector2f &size) const {
  Places places;
  const float shorter = std::min(size.x(), size.y());
  const float pad = std::clamp(shorter * 0.04f, 2.0f, 8.0f);
  const float line = textSize() > 0.0f
                         ? textSize() * 1.5f
                         : std::clamp(shorter * 0.08f, 10.0f, 18.0f) * 1.5f;
  const float x = pad, y = pad;
  const float width = std::max(1.0f, size.x() - 2.0f * pad);
  float height = std::max(1.0f, size.y() - 2.0f * pad);
  if (height > line * 4.0f) {
    height -= line + pad;
    places.words = {x, y + height + pad, width, line};
  }
  places.beside = width >= height;
  const float strip = std::clamp(shorter * 0.12f, 6.0f, 40.0f);
  const float strips = (strip + pad) * (_impl->opacity ? 2.0f : 1.0f);
  if (places.beside) {
    const float left = std::max(1.0f, width - strips);
    places.square = {x, y, left, height};
    places.hue = {x + left + pad, y, strip, height};
    if (_impl->opacity)
      places.opacity = {x + left + pad * 2.0f + strip, y, strip, height};
  } else {
    const float left = std::max(1.0f, height - strips);
    places.square = {x, y, width, left};
    places.hue = {x, y + left + pad, width, strip};
    if (_impl->opacity)
      places.opacity = {x, y + left + pad * 2.0f + strip, width, strip};
  }
  return places;
}

void PhColorPickerLayerComponent::pointed(const PhLayerPointer &pointer) {
  using Phase = PhScenePointer::Phase;
  using Part = Impl::Part;
  const Places where = places(pointer.size);
  if (pointer.phase == Phase::Release || pointer.phase == Phase::Cancel) {
    _impl->held.erase(pointer.pointer);
    return;
  }
  if (pointer.phase == Phase::Scroll)
    return;
  if (pointer.phase == Phase::Press) {
    // On the words a double click takes it back; two quick taps at two places
    // near each other in the square are two colours.
    if (isIn(where.square, pointer.at))
      _impl->held[pointer.pointer] = Part::Square;
    else if (isIn(where.hue, pointer.at))
      _impl->held[pointer.pointer] = Part::Hue;
    else if (isIn(where.opacity, pointer.at))
      _impl->held[pointer.pointer] = Part::Opacity;
    else if (isSecondPress() && isIn(where.words, pointer.at))
      setValue(_impl->initial);
  }
  const auto held = _impl->held.find(pointer.pointer);
  if (held == _impl->held.end())
    return;
  float opacity = _impl->value.a;
  if (held->second == Part::Square) {
    const PhVector2f part = partOf(where.square, pointer.at);
    _impl->marks.s = part.x();
    _impl->marks.v = 1.0f - part.y();
  } else {
    const PhVector2f part = partOf(
        held->second == Part::Hue ? where.hue : where.opacity, pointer.at);
    const float along = where.beside ? part.y() : part.x();
    if (held->second == Part::Hue)
      _impl->marks.h = along * 360.0f;
    else
      opacity = where.beside ? 1.0f - along : along;
  }
  touch(); // a mark may move where the colour does not
  const PhColor made =
      PhColor::fromHSV(_impl->marks.h, _impl->marks.s, _impl->marks.v, opacity);
  if (made == _impl->value)
    return;
  _impl->value = made;
  tell("value", told());
}

void PhColorPickerLayerComponent::onStop() {
  _impl->held.clear();
  PhControlLayerComponent::onStop();
}

void PhColorPickerLayerComponent::paint(PhPanelPainter &painter,
                                        const PhVector2f &size) const {
  painter.rect({0.0f, 0.0f, size.x(), size.y()}, background(),
               std::min(6.0f, std::min(size.x(), size.y()) * 0.15f));
  const Places where = places(size);
  const PhColor white{1.0f, 1.0f, 1.0f, 1.0f};
  const PhColor black{0.0f, 0.0f, 0.0f, 1.0f};
  const PhColor seen = _impl->value.clamp().withAlpha(1.0f);

  painter.shade(where.square, white, PhColor::fromHSV(_impl->marks.h, 1, 1),
                black, black);
  for (int i = 0; i < 6; ++i) {
    const auto part = static_cast<float>(i) / 6.0f;
    const PhColor from = PhColor::fromHSV(part * 360.0f, 1, 1);
    const PhColor to = PhColor::fromHSV(part * 360.0f + 60.0f, 1, 1);
    const PhRectf &hue = where.hue;
    if (where.beside)
      painter.shade({hue.x(), hue.y() + part * hue.height(), hue.width(),
                     hue.height() / 6.0f},
                    from, from, to, to);
    else
      painter.shade({hue.x() + part * hue.width(), hue.y(), hue.width() / 6.0f,
                     hue.height()},
                    from, to, from, to);
  }
  if (const PhRectf &strip = where.opacity; strip.width() > 0.0f) {
    // Over something light and something dark, to be seen through.
    painter.rect(strip, mix(black, white, 0.75f));
    if (where.beside)
      painter.rect({strip.x() + strip.width() * 0.5f, strip.y(),
                    strip.width() * 0.5f, strip.height()},
                   mix(black, white, 0.35f));
    else
      painter.rect({strip.x(), strip.y() + strip.height() * 0.5f, strip.width(),
                    strip.height() * 0.5f},
                   mix(black, white, 0.35f));
    const PhColor none = seen.withAlpha(0.0f);
    if (where.beside)
      painter.shade(strip, seen, seen, none, none);
    else
      painter.shade(strip, none, seen, none, seen);
  }

  // Light in dark: seen on any colour.
  const auto mark = [&](const PhRectf &strip, float along) {
    PhRectf bar;
    if (where.beside)
      bar = {strip.x() - 1.0f, strip.y() + along * strip.height() - 2.5f,
             strip.width() + 2.0f, 5.0f};
    else
      bar = {strip.x() + along * strip.width() - 2.5f, strip.y() - 1.0f, 5.0f,
             strip.height() + 2.0f};
    painter.rect(bar, black, 2.0f);
    painter.rect({bar.x() + 1.0f, bar.y() + 1.0f, bar.width() - 2.0f,
                  bar.height() - 2.0f},
                 white, 1.0f);
  };
  mark(where.hue, _impl->marks.h / 360.0f);
  if (where.opacity.width() > 0.0f) {
    const float a = std::clamp(_impl->value.a, 0.0f, 1.0f);
    mark(where.opacity, where.beside ? 1.0f - a : a);
  }
  const PhVector2f at{where.square.x() + _impl->marks.s * where.square.width(),
                      where.square.y() +
                          (1.0f - _impl->marks.v) * where.square.height()};
  const float dot =
      std::clamp(std::min(size.x(), size.y()) * 0.035f, 5.0f, 12.0f);
  painter.disc(at, dot + 1.0f, black);
  painter.disc(at, dot, white);
  painter.disc(at, dot - 2.0f, seen);

  if (const PhRectf &words = where.words; words.width() > 0.0f) {
    const float height = words.height() / 1.5f;
    painter.rect({words.x(), words.y(), words.height() * 1.4f, words.height()},
                 seen, 3.0f);
    const PhRectf rest{words.x() + words.height() * 1.4f + 6.0f, words.y(),
                       words.width() - words.height() * 1.4f - 6.0f,
                       words.height()};
    painter.text(label(), rest, height, textColor(), PhTextAlign::Left);
    if (label().empty() || rest.width() > height * 9.0f)
      painter.text(_impl->value.clamp().toHex(_impl->opacity), rest, height,
                   mix(background(), textColor(), 0.7f), PhTextAlign::Right);
  }
}

PH_REGISTRATION {
  using Picker = PhColorPickerLayerComponent;
  PhType<Picker>("ColorPickerLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhControlLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Color Picker")
      .typeMeta(PhMeta::PresetCategory, "Control")
      .property("value", &Picker::value, &Picker::setValue)
      .meta(PhMeta::Description,
            "The colour chosen. Link the colour of a light or of a layer to "
            "it.")
      .property("initial", &Picker::initial, &Picker::setInitial)
      .meta(PhMeta::Description,
            "Where a double click on the words below takes it back to.")
      .property("opacity", &Picker::opacity, &Picker::setOpacity)
      .meta(PhMeta::Description,
            "A strip for how much is seen through it, too.");
}
