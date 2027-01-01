#include "scene/composite/components/PhTextOutlineLayerComponent.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/components/PhShapeParts.hpp"

#include <algorithm>
#include <cmath>
#include <string_view>

using Outline = PhTextOutlineLayerComponent;
using Style = Outline::Style;

struct PhTextOutlineLayerComponent::Impl {
  float width = 8.0f;
  Join join = Join::Round;
  Style style = Style::Line;
  PhVector2f offset{0.0f, 0.0f};
  GradientOver over = GradientOver::Text;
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
Outline::Style Outline::style() const { return _impl->style; }
void Outline::setStyle(Style style) {
  if (_impl->style == style)
    return;
  _impl->style = style;
  notifyPropertyChanged("style");
}
PhVector2f Outline::offset() const { return _impl->offset; }
void Outline::setOffset(const PhVector2f &offset) {
  if (!std::isfinite(offset.x()) || !std::isfinite(offset.y()) ||
      _impl->offset == offset)
    return;
  _impl->offset = offset;
  notifyPropertyChanged("offset");
}
bool Outline::isSeen() const {
  return paint() != Fill::None &&
         (_impl->width > 0.0f || _impl->style != Style::Line);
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

Outline::GradientOver Outline::gradientOver() const { return _impl->over; }
void Outline::setGradientOver(GradientOver over) {
  if (_impl->over == over)
    return;
  _impl->over = over;
  notifyPropertyChanged("gradientOver");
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
  const Outline *before = nullptr;
  for (const auto *other : layer()->getComponents<Outline>()) {
    if (other == this)
      break;
    if (other->isEnabled() && other->isSeen())
      before = other;
  }
  if (before) {
    within = colorOf(before->hasGradient(), before->lineGradient(),
                     before->lineColor());
    if (before->style() == Style::Extrusion) {
      setStyle(Style::Extrusion);
      setOffset(before->offset());
    }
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
      .beginEnum<Style>("TextOutlineStyle")
      .value("Line", Style::Line)
      .value("Shadow", Style::Shadow)
      .value("Extrusion", Style::Extrusion)
      .endEnum()
      .readOnlyProperty("hasGradient", &Outline::hasGradient)
      .meta(PhMeta::EditorVisible, false)
      .property("lineWidth", &Outline::lineWidth, &Outline::setLineWidth)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "What it adds to the width of the one before it, in pixels of the "
            "layer: half of it is to be seen, as of the outline of the Text. "
            "With 0 a Line is none, and a Shadow or an Extrusion as large as "
            "the one before it.")
      .property("style", &Outline::style, &Outline::setStyle)
      .meta(PhMeta::Description,
            "A line around the letters, a shadow of them, or an extrusion: "
            "that all the way from the letters to where Offset moves it.")
      .property("offset", &Outline::offset, &Outline::setOffset)
      .meta(PhMeta::Description,
            "How far it is moved away from the letters to the right and up, in "
            "pixels of the layer.")
      .property("paint", &Outline::paint, &Outline::setPaint)
      .property("lineColor", &Outline::lineColor, &Outline::setLineColor)
      .meta(PhMeta::EditorVisibleWhen, "paint")
      .meta(PhMeta::EditorVisibleEquals, Outline::Fill::Solid)
      .property("lineGradient", &Outline::lineGradient,
                &Outline::setLineGradient)
      .meta(PhMeta::EditorVisibleWhen, "hasGradient")
      .property("gradientOver", &Outline::gradientOver,
                &Outline::setGradientOver)
      .meta(PhMeta::EditorVisibleWhen, "hasGradient")
      .meta(PhMeta::Description,
            "All of the text, or each of its lines or letters, as of the "
            "gradient of the Text.");
  phRegisterShapeGradient(type, {"paint"});
  type.property("lineJoin", &Outline::lineJoin, &Outline::setLineJoin)
      .meta(PhMeta::Description, "Its corners.");
}
