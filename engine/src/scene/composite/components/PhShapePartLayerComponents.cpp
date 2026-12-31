#include "scene/composite/components/PhShapePartLayerComponents.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/components/PhShapeParts.hpp"

using Fill = PhShapeLayerComponent::Fill;
using Overlay = PhShapeProvider2d::Overlay;

// ── A fill ───────────────────────────────────────────────────────────────────

struct PhShapeFillLayerComponent::Impl {
  PhShapeFillPart part{PhColor(1.0f, 1.0f, 1.0f, 1.0f)};
};

PhShapeFillLayerComponent::PhShapeFillLayerComponent()
    : _impl(std::make_unique<Impl>()) {
  // In one colour it would hide the shape's own.
  _impl->part.paint.setFill(Fill::Linear);
}
PhShapeFillLayerComponent::~PhShapeFillLayerComponent() = default;

Fill PhShapeFillLayerComponent::fill() const {
  return _impl->part.paint.fill();
}
void PhShapeFillLayerComponent::setFill(Fill fill) {
  changed(_impl->part.paint.setFill(fill), "fill");
}
bool PhShapeFillLayerComponent::hasGradient() const {
  return _impl->part.paint.hasGradient();
}
bool PhShapeFillLayerComponent::isGradientRound() const {
  return _impl->part.paint.isRound();
}
bool PhShapeFillLayerComponent::hasGradientEnds() const {
  return _impl->part.paint.hasEnds();
}
PhColor PhShapeFillLayerComponent::fillColor() const {
  return _impl->part.paint.color();
}
void PhShapeFillLayerComponent::setFillColor(const PhColor &c) {
  changed(_impl->part.paint.setColor(c), "fillColor");
}
float PhShapeFillLayerComponent::fillOpacity() const {
  return _impl->part.paint.opacity();
}
void PhShapeFillLayerComponent::setFillOpacity(float opacity) {
  changed(_impl->part.paint.setOpacity(opacity), "fillOpacity");
}
PhGradient PhShapeFillLayerComponent::fillGradient() const {
  return _impl->part.paint.gradient();
}
void PhShapeFillLayerComponent::setFillGradient(const PhGradient &gradient) {
  changed(_impl->part.paint.setGradient(gradient), "fillGradient");
}
PhVector2f PhShapeFillLayerComponent::gradientStart() const {
  return _impl->part.paint.start();
}
void PhShapeFillLayerComponent::setGradientStart(const PhVector2f &at) {
  changed(_impl->part.paint.setStart(at), "gradientStart");
}
PhVector2f PhShapeFillLayerComponent::gradientEnd() const {
  return _impl->part.paint.end();
}
void PhShapeFillLayerComponent::setGradientEnd(const PhVector2f &at) {
  changed(_impl->part.paint.setEnd(at), "gradientEnd");
}
PhVector2f PhShapeFillLayerComponent::gradientFocus() const {
  return _impl->part.paint.focus();
}
void PhShapeFillLayerComponent::setGradientFocus(const PhVector2f &at) {
  changed(_impl->part.paint.setFocus(at), "gradientFocus");
}
float PhShapeFillLayerComponent::gradientAspect() const {
  return _impl->part.paint.aspect();
}
void PhShapeFillLayerComponent::setGradientAspect(float aspect) {
  changed(_impl->part.paint.setAspect(aspect), "gradientAspect");
}
PhVectorPaint::Spread PhShapeFillLayerComponent::gradientSpread() const {
  return _impl->part.paint.spread();
}
void PhShapeFillLayerComponent::setGradientSpread(Spread spread) {
  changed(_impl->part.paint.setSpread(spread), "gradientSpread");
}
float PhShapeFillLayerComponent::gradientOffset() const {
  return _impl->part.paint.offset();
}
void PhShapeFillLayerComponent::setGradientOffset(float offset) {
  changed(_impl->part.paint.setOffset(offset), "gradientOffset");
}

bool PhShapeFillLayerComponent::updatePart(const PhShapeOutline &outline) {
  _impl->part.update(outline);
  return false; // what is inside is another only when the outline is
}
bool PhShapeFillLayerComponent::isFilled() const {
  return fill() != Fill::None;
}
Overlay PhShapeFillLayerComponent::mesh(const PhShapeOutline &outline) {
  return {_impl->part.shape(outline), &_impl->part.paint.material};
}
void PhShapeFillLayerComponent::drawPart(
    PhVectorCanvas2d &canvas, const PhShapeOutline &outline,
    const PhVectorTransform &places,
    const PhShapeProvider2d::Look &look) const {
  _impl->part.draw(canvas, outline, places, look);
}

// ── A line ───────────────────────────────────────────────────────────────────

struct PhShapeLineLayerComponent::Impl {
  PhShapeLinePart part{PhColor(0.0f, 0.0f, 0.0f, 1.0f), 4.0f};
};

PhShapeLineLayerComponent::PhShapeLineLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhShapeLineLayerComponent::~PhShapeLineLayerComponent() = default;

float PhShapeLineLayerComponent::lineWidth() const {
  return _impl->part.width();
}
void PhShapeLineLayerComponent::setLineWidth(float width) {
  changed(_impl->part.setWidth(width), "lineWidth");
}
Fill PhShapeLineLayerComponent::paint() const {
  return _impl->part.paint.fill();
}
void PhShapeLineLayerComponent::setPaint(Fill paint) {
  changed(_impl->part.paint.setFill(paint), "paint");
}
bool PhShapeLineLayerComponent::hasGradient() const {
  return _impl->part.paint.hasGradient();
}
bool PhShapeLineLayerComponent::isGradientRound() const {
  return _impl->part.paint.isRound();
}
bool PhShapeLineLayerComponent::hasGradientEnds() const {
  return _impl->part.paint.hasEnds();
}
PhColor PhShapeLineLayerComponent::lineColor() const {
  return _impl->part.paint.color();
}
void PhShapeLineLayerComponent::setLineColor(const PhColor &c) {
  changed(_impl->part.paint.setColor(c), "lineColor");
}
PhGradient PhShapeLineLayerComponent::lineGradient() const {
  return _impl->part.paint.gradient();
}
void PhShapeLineLayerComponent::setLineGradient(const PhGradient &gradient) {
  changed(_impl->part.paint.setGradient(gradient), "lineGradient");
}
PhVector2f PhShapeLineLayerComponent::gradientStart() const {
  return _impl->part.paint.start();
}
void PhShapeLineLayerComponent::setGradientStart(const PhVector2f &at) {
  changed(_impl->part.paint.setStart(at), "gradientStart");
}
PhVector2f PhShapeLineLayerComponent::gradientEnd() const {
  return _impl->part.paint.end();
}
void PhShapeLineLayerComponent::setGradientEnd(const PhVector2f &at) {
  changed(_impl->part.paint.setEnd(at), "gradientEnd");
}
PhVector2f PhShapeLineLayerComponent::gradientFocus() const {
  return _impl->part.paint.focus();
}
void PhShapeLineLayerComponent::setGradientFocus(const PhVector2f &at) {
  changed(_impl->part.paint.setFocus(at), "gradientFocus");
}
float PhShapeLineLayerComponent::gradientAspect() const {
  return _impl->part.paint.aspect();
}
void PhShapeLineLayerComponent::setGradientAspect(float aspect) {
  changed(_impl->part.paint.setAspect(aspect), "gradientAspect");
}
PhVectorPaint::Spread PhShapeLineLayerComponent::gradientSpread() const {
  return _impl->part.paint.spread();
}
void PhShapeLineLayerComponent::setGradientSpread(Spread spread) {
  changed(_impl->part.paint.setSpread(spread), "gradientSpread");
}
float PhShapeLineLayerComponent::gradientOffset() const {
  return _impl->part.paint.offset();
}
void PhShapeLineLayerComponent::setGradientOffset(float offset) {
  changed(_impl->part.paint.setOffset(offset), "gradientOffset");
}
PhShapeLineLayerComponent::Cap PhShapeLineLayerComponent::lineCap() const {
  return _impl->part.cap();
}
void PhShapeLineLayerComponent::setLineCap(Cap cap) {
  changed(_impl->part.setCap(cap), "lineCap");
}
PhShapeLineLayerComponent::Join PhShapeLineLayerComponent::lineJoin() const {
  return _impl->part.join();
}
void PhShapeLineLayerComponent::setLineJoin(Join join) {
  changed(_impl->part.setJoin(join), "lineJoin");
}
float PhShapeLineLayerComponent::miterLimit() const {
  return _impl->part.miterLimit();
}
void PhShapeLineLayerComponent::setMiterLimit(float limit) {
  changed(_impl->part.setMiterLimit(limit), "miterLimit");
}
float PhShapeLineLayerComponent::dash() const { return _impl->part.dash(); }
void PhShapeLineLayerComponent::setDash(float length) {
  changed(_impl->part.setDash(length), "dash");
}
float PhShapeLineLayerComponent::gap() const { return _impl->part.gap(); }
void PhShapeLineLayerComponent::setGap(float length) {
  changed(_impl->part.setGap(length), "gap");
}
float PhShapeLineLayerComponent::dashOffset() const {
  return _impl->part.dashOffset();
}
void PhShapeLineLayerComponent::setDashOffset(float length) {
  changed(_impl->part.setDashOffset(length), "dashOffset");
}
float PhShapeLineLayerComponent::lineStart() const {
  return _impl->part.from();
}
void PhShapeLineLayerComponent::setLineStart(float at) {
  changed(_impl->part.setFrom(at), "lineStart");
}
float PhShapeLineLayerComponent::lineEnd() const { return _impl->part.to(); }
void PhShapeLineLayerComponent::setLineEnd(float at) {
  changed(_impl->part.setTo(at), "lineEnd");
}

bool PhShapeLineLayerComponent::updatePart(const PhShapeOutline &outline) {
  return _impl->part.update(outline);
}
Overlay PhShapeLineLayerComponent::mesh(const PhShapeOutline &outline) {
  return {_impl->part.shape(outline), &_impl->part.paint.material};
}
void PhShapeLineLayerComponent::drawPart(
    PhVectorCanvas2d &canvas, const PhShapeOutline &outline,
    const PhVectorTransform &places,
    const PhShapeProvider2d::Look &look) const {
  _impl->part.draw(canvas, outline, places, look);
}

PH_REGISTRATION {
  PhType<PhShapePartLayerComponent>("ShapePartLayerComponent")
      .module("SceneComposite")
      .base<PhLayerComponent>();

  PhType<PhShapeFillLayerComponent> fill("ShapeFillLayerComponent");
  fill.module("SceneComposite")
      .constructor<>()
      .base<PhShapePartLayerComponent>()
      .typeMeta(PhMeta::PresetCategory, "Composite")
      .typeMeta(PhMeta::RequiresComponents, "ShapeLayerComponent")
      .typeMeta(PhMeta::Label, "Shape Fill")
      .typeMeta(
          PhMeta::Description,
          "One more fill of the Shape: over it, or under it where this is "
          "listed before the Shape.");
  phRegisterShapeFill(fill);

  using Line = PhShapeLineLayerComponent;
  PhType<Line> line("ShapeLineLayerComponent");
  line.module("SceneComposite")
      .constructor<>()
      .base<PhShapePartLayerComponent>()
      .typeMeta(PhMeta::PresetCategory, "Composite")
      .typeMeta(PhMeta::RequiresComponents, "ShapeLayerComponent")
      .typeMeta(PhMeta::Label, "Shape Line")
      .typeMeta(PhMeta::Description,
                "One more line along the outline of the Shape: over it, or "
                "under it where this is listed before the Shape.")
      .readOnlyProperty("hasGradient", &Line::hasGradient)
      .meta(PhMeta::EditorVisible, false)
      .property("lineWidth", &Line::lineWidth, &Line::setLineWidth)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description, "In pixels of the layer. 0 is none.")
      .property("paint", &Line::paint, &Line::setPaint)
      .property("lineColor", &Line::lineColor, &Line::setLineColor)
      .meta(PhMeta::EditorVisibleWhen, "paint")
      .meta(PhMeta::EditorVisibleEquals, Fill::Solid)
      .property("lineGradient", &Line::lineGradient, &Line::setLineGradient)
      .meta(PhMeta::EditorVisibleWhen, "hasGradient");
  phRegisterShapeGradient(line, {"paint"});
  phRegisterShapeLine(line);
}
