#include "scene/composite/components/PhTextOutlineLayerComponent.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/components/PhShapeParts.hpp"

#include <algorithm>
#include <cmath>
#include <string_view>

using Outline = PhTextOutlineLayerComponent;

struct PhTextOutlineLayerComponent::Impl {
  float width = 8.0f;
  Join join = Join::Round;
  std::shared_ptr<PhShapePaint> look =
      std::make_shared<PhShapePaint>(PhColor(0.0f, 0.0f, 0.0f, 1.0f));

  // Something was set, and is another now or not.
  static void changed(Outline &of, bool is, std::string_view name) {
    if (is)
      of.notifyPropertyChanged(name);
  }
};

Outline::PhTextOutlineLayerComponent() : _impl(std::make_unique<Impl>()) {
  _impl->look->material.isMixed = true;
}
Outline::~PhTextOutlineLayerComponent() = default;

float Outline::lineWidth() const { return _impl->width; }
void Outline::setLineWidth(float width) {
  width = std::max(width, 0.0f);
  if (!std::isfinite(width) || _impl->width == width)
    return;
  _impl->width = width;
  notifyPropertyChanged("lineWidth");
}
Outline::Join Outline::lineJoin() const { return _impl->join; }
void Outline::setLineJoin(Join join) {
  if (_impl->join == join)
    return;
  _impl->join = join;
  notifyPropertyChanged("lineJoin");
}
bool Outline::isSeen() const {
  return _impl->width > 0.0f && paint() != Fill::None;
}

Outline::Fill Outline::paint() const { return _impl->look->fill(); }
void Outline::setPaint(Fill paint) {
  Impl::changed(*this, _impl->look->setFill(paint), "paint");
}
bool Outline::hasGradient() const { return _impl->look->hasGradient(); }
bool Outline::isGradientRound() const { return _impl->look->isRound(); }
bool Outline::hasGradientEnds() const { return _impl->look->hasEnds(); }
PhColor Outline::lineColor() const { return _impl->look->color(); }
void Outline::setLineColor(const PhColor &c) {
  Impl::changed(*this, _impl->look->setColor(c), "lineColor");
}
PhGradient Outline::lineGradient() const { return _impl->look->gradient(); }
void Outline::setLineGradient(const PhGradient &gradient) {
  Impl::changed(*this, _impl->look->setGradient(gradient), "lineGradient");
}
PhVector2f Outline::gradientStart() const { return _impl->look->start(); }
void Outline::setGradientStart(const PhVector2f &at) {
  Impl::changed(*this, _impl->look->setStart(at), "gradientStart");
}
PhVector2f Outline::gradientEnd() const { return _impl->look->end(); }
void Outline::setGradientEnd(const PhVector2f &at) {
  Impl::changed(*this, _impl->look->setEnd(at), "gradientEnd");
}
PhVector2f Outline::gradientFocus() const { return _impl->look->focus(); }
void Outline::setGradientFocus(const PhVector2f &at) {
  Impl::changed(*this, _impl->look->setFocus(at), "gradientFocus");
}
float Outline::gradientAspect() const { return _impl->look->aspect(); }
void Outline::setGradientAspect(float aspect) {
  Impl::changed(*this, _impl->look->setAspect(aspect), "gradientAspect");
}
Outline::Spread Outline::gradientSpread() const {
  return _impl->look->spread();
}
void Outline::setGradientSpread(Spread spread) {
  Impl::changed(*this, _impl->look->setSpread(spread), "gradientSpread");
}
float Outline::gradientOffset() const { return _impl->look->offset(); }
void Outline::setGradientOffset(float offset) {
  Impl::changed(*this, _impl->look->setOffset(offset), "gradientOffset");
}

const std::shared_ptr<PhShapePaint> &Outline::look() const {
  return _impl->look;
}

void Outline::onMadeNew() {
  const auto *text =
      layer() ? layer()->getComponent<PhTextLayerComponent>() : nullptr;
  if (!text)
    return;
  setLineWidth(
      std::max(std::round(static_cast<float>(text->fontSize()) / 12.0f), 1.0f));
  const auto colorOf = [](bool hasGradient, const PhGradient &gradient,
                          const PhColor &color) {
    return hasGradient ? gradient.color(0.5f) : color;
  };
  PhColor within =
      text->hasOutline()
          ? colorOf(text->hasOutlineGradient(), text->outlineGradient(),
                    text->outlineColor())
          : colorOf(text->hasGradient(), text->fillGradient(), text->color());
  for (const auto *other : layer()->getComponents<Outline>()) {
    if (other == this)
      break;
    if (other->isEnabled() && other->isSeen())
      within = colorOf(other->hasGradient(), other->lineGradient(),
                       other->lineColor());
  }
  const float light =
      0.2126f * within.r + 0.7152f * within.g + 0.0722f * within.b;
  setLineColor(light < 0.5f ? PhColor(1.0f, 1.0f, 1.0f, 1.0f)
                            : PhColor(0.0f, 0.0f, 0.0f, 1.0f));
}

PH_REGISTRATION {
  PhType<Outline> type("TextOutlineLayerComponent");
  type.module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::PresetCategory, "Composite")
      .typeMeta(PhMeta::RequiresComponents, "TextLayerComponent")
      .typeMeta(PhMeta::Label, "Text Outline")
      .typeMeta(PhMeta::Description,
                "One more outline of the Text, around the one before it: that "
                "of the Text itself, or of the Text Outline listed above this "
                "one.")
      .readOnlyProperty("hasGradient", &Outline::hasGradient)
      .meta(PhMeta::EditorVisible, false)
      .property("lineWidth", &Outline::lineWidth, &Outline::setLineWidth)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "What it adds to the width of the one before it, in pixels of the "
            "layer: half of it is to be seen, as of the outline of the Text. 0 "
            "is none.")
      .property("paint", &Outline::paint, &Outline::setPaint)
      .property("lineColor", &Outline::lineColor, &Outline::setLineColor)
      .meta(PhMeta::EditorVisibleWhen, "paint")
      .meta(PhMeta::EditorVisibleEquals, Outline::Fill::Solid)
      .property("lineGradient", &Outline::lineGradient,
                &Outline::setLineGradient)
      .meta(PhMeta::EditorVisibleWhen, "hasGradient");
  phRegisterShapeGradient(type, {"paint"});
  type.property("lineJoin", &Outline::lineJoin, &Outline::setLineJoin)
      .meta(PhMeta::Description, "Its corners.");
}
