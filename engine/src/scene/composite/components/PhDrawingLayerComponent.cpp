#include "scene/composite/components/PhDrawingLayerComponent.hpp"

#include "font/PhFontFace.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhVariantCast.hpp"
#include "render/PhDrawing.hpp"
#include "render/PhPanelPainter.hpp"
#include "resource/font/PhFontResource.hpp"
#include "scene/PhComponentRules.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <utility>

namespace {

// What is no place has numbers that are none.
std::vector<PhVector2f> placesIn(const std::vector<PhVariant> &list) {
  constexpr float kNone = std::numeric_limits<float>::quiet_NaN();
  std::vector<PhVector2f> places;
  places.reserve(list.size());
  for (const PhVariant &item : list) {
    const auto place = PhVariantCast::convert<PhVector2f>(item);
    places.push_back(place ? *place : PhVector2f{kNone, kNone});
  }
  return places;
}

} // namespace

struct PhDrawingLayerComponent::Impl {
  explicit Impl(PhDrawingLayerComponent *component) : status(component) {}

  PhVector2f drawingSize{0.0f, 0.0f};
  bool clip = true;
  PhRef<PhFontResource> font;
  bool takesPointer = false;
  PhStatus status;

  PhDrawing drawing;
  std::shared_ptr<const PhDrawing> shown; // by show(), the last

  PhDrawingShape shape;
  PhDrawingMaterial2d material;
  PhDrawingShape::Frame frame;
  std::shared_ptr<const PhFontFace> face;
  size_t made = 0; // of the drawing's parts, those in `shape`
  bool stale = true;

  void clear() {
    drawing.clear();
    stale = true;
  }
};

PhDrawingLayerComponent::PhDrawingLayerComponent()
    : _impl(std::make_unique<Impl>(this)) {}
PhDrawingLayerComponent::~PhDrawingLayerComponent() = default;

PhVector2f PhDrawingLayerComponent::drawingSize() const {
  return _impl->drawingSize;
}
void PhDrawingLayerComponent::setDrawingSize(const PhVector2f &size) {
  const PhVector2f fitted{std::max(0.0f, size.x()), std::max(0.0f, size.y())};
  if (_impl->drawingSize == fitted)
    return;
  _impl->drawingSize = fitted;
  notifyPropertyChanged("drawingSize");
}
bool PhDrawingLayerComponent::clip() const { return _impl->clip; }
void PhDrawingLayerComponent::setClip(bool clip) {
  if (_impl->clip == clip)
    return;
  _impl->clip = clip;
  notifyPropertyChanged("clip");
}
PhRef<PhFontResource> PhDrawingLayerComponent::font() const {
  return _impl->font.shared();
}
void PhDrawingLayerComponent::setFont(PhRef<PhFontResource> font) {
  if (_impl->font.shared() == font.shared())
    return;
  _impl->font = font.shared();
  notifyPropertyChanged("font");
}
bool PhDrawingLayerComponent::takesPointer() const {
  return _impl->takesPointer;
}
void PhDrawingLayerComponent::setTakesPointer(bool takes) {
  if (_impl->takesPointer == takes)
    return;
  _impl->takesPointer = takes;
  notifyPropertyChanged("takesPointer");
}
PhDiagnostic PhDrawingLayerComponent::status() const {
  return _impl->status.get();
}

void PhDrawingLayerComponent::clear() { _impl->clear(); }
void PhDrawingLayerComponent::place(const PhVector2f &at, float turn,
                                    float scale) {
  _impl->drawing.place(at, turn, scale);
}
void PhDrawingLayerComponent::line(const PhVector2f &from, const PhVector2f &to,
                                   const PhColor &color, float width) {
  _impl->drawing.line({from, to}, width, color);
}
void PhDrawingLayerComponent::lines(const std::vector<PhVector2f> &points,
                                    const PhColor &color, float width,
                                    bool closed) {
  _impl->drawing.line(points, width, color, closed);
}
void PhDrawingLayerComponent::rect(const PhVector2f &corner,
                                   const PhVector2f &size, const PhColor &color,
                                   float lineWidth, float radius) {
  _impl->drawing.rect(
      {corner.x() + size.x() * 0.5f, corner.y() + size.y() * 0.5f}, size, color,
      radius, lineWidth);
}
void PhDrawingLayerComponent::circle(const PhVector2f &center, float radius,
                                     const PhColor &color, float lineWidth) {
  _impl->drawing.ellipse(center, {radius * 2.0f, radius * 2.0f}, color,
                         lineWidth);
}
void PhDrawingLayerComponent::ellipse(const PhVector2f &center,
                                      const PhVector2f &size,
                                      const PhColor &color, float lineWidth,
                                      float turn) {
  _impl->drawing.ellipse(center, size, color, lineWidth, turn);
}
void PhDrawingLayerComponent::arc(const PhVector2f &center, float radius,
                                  float from, float to, const PhColor &color,
                                  float lineWidth) {
  _impl->drawing.ellipse(center, {radius * 2.0f, radius * 2.0f}, color,
                         lineWidth, 0.0f, from, to);
}
void PhDrawingLayerComponent::polygon(const std::vector<PhVector2f> &points,
                                      const PhColor &color) {
  _impl->drawing.shape(points, color);
}
void PhDrawingLayerComponent::linesOfList(const std::vector<PhVariant> &points,
                                          const PhColor &color, float width,
                                          bool closed, bool smooth, float dash,
                                          float gap, float dashOffset,
                                          float start, float end) {
  PhDrawing::Pen pen;
  pen.width = width;
  pen.closed = closed;
  pen.smooth = smooth;
  pen.dash = dash;
  pen.gap = gap;
  pen.dashOffset = dashOffset;
  pen.from = start;
  pen.to = end;
  _impl->drawing.line(placesIn(points), color, pen);
}
void PhDrawingLayerComponent::polygonOfList(
    const std::vector<PhVariant> &points, const PhColor &color) {
  std::vector<PhVector2f> places = placesIn(points);
  std::erase_if(places, [](const PhVector2f &place) {
    return !std::isfinite(place.x()) || !std::isfinite(place.y());
  });
  polygon(places, color);
}
void PhDrawingLayerComponent::text(const std::string &text,
                                   const PhVector2f &at, float height,
                                   const PhColor &color, PhTextAlign align) {
  _impl->drawing.text(text, at, height, color, align);
}

void PhDrawingLayerComponent::show(std::shared_ptr<const PhDrawing> drawing,
                                   bool keep) {
  if (_impl->shown == drawing)
    return;
  if (!keep)
    _impl->clear();
  if (drawing)
    _impl->drawing.add(*drawing);
  _impl->shown = std::move(drawing);
}
size_t PhDrawingLayerComponent::count() const { return _impl->drawing.count(); }

const PhShape2d *PhDrawingLayerComponent::shape() const {
  return &_impl->shape.shape();
}
PhMaterial2d *PhDrawingLayerComponent::material() const {
  return &_impl->material;
}

void PhDrawingLayerComponent::onUpdateContent() {
  auto *node = layer();
  if (!node)
    return;
  Impl &d = *_impl;
  std::shared_ptr<const PhFontFace> face;
  if (d.font) {
    d.font->load();
    face = d.font->face();
  } else {
    face = PhPanelPainter::systemFace();
  }
  if (face && !face->isReady())
    face.reset();
  PhDrawingShape::Frame frame;
  frame.pixels = {std::max(1.0f, node->size().x()),
                  std::max(1.0f, node->size().y())};
  frame.frame = {
      d.drawingSize.x() > 0.0f ? d.drawingSize.x() : frame.pixels.x(),
      d.drawingSize.y() > 0.0f ? d.drawingSize.y() : frame.pixels.y()};
  frame.clip = d.clip;
  if (!d.stale && d.face == face && d.frame == frame &&
      d.made == d.drawing.parts().size())
    return;
  if (d.stale || d.face != face || d.frame != frame) {
    d.stale = false;
    d.face = std::move(face);
    d.frame = frame;
    d.shape.setFrame(frame);
    d.shape.clear();
    d.made = 0;
  }
  bool full = false;
  while (d.made < d.drawing.parts().size()) {
    const size_t parts = d.drawing.parts().size();
    if (d.shape.add(*d.drawing.parts()[d.made], d.face.get())) {
      ++d.made;
      continue;
    }
    full = true;
    if (parts == 1) {
      d.made = 1; // as much of it as there is room for
      break;
    }
    // What was drawn first goes: a good part at once, as the rest is made
    // anew.
    d.drawing.dropParts(std::max<size_t>(1, parts / 4));
    d.shape.clear();
    d.made = 0;
  }
  if (full)
    d.status.warning("Too much is drawn: the oldest of it is gone. Clear it "
                     "now and then, or draw less.");
  else if (d.status.severity() != PhSeverity::Warning || d.drawing.empty())
    d.status.ok(std::format("{} drawn.", d.drawing.count()));
}

void PhDrawingLayerComponent::onStart() {
  _impl->clear();
  _impl->shown.reset();
}
void PhDrawingLayerComponent::onStop() {
  _impl->clear();
  _impl->shown.reset();
  _impl->status.notInUse();
}

PH_REGISTRATION {
  using Drawing = PhDrawingLayerComponent;
  PhType<Drawing>("DrawingLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Drawing")
      .typeMeta(PhMeta::PresetCategory, "Composite")
      .typeMeta(PhMeta::PresetCompanions, "RendererLayerComponent")
      .typeMeta(PhMeta::Description,
                "A layer to draw lines, shapes and texts on while the scene "
                "runs: from a script beside it, or from a graph with Show "
                "Drawing. Places are from the top-left, y down.")
      .typeMeta(
          PhMeta::ExclusiveRoles,
          phExclusiveRoles(PhShapeProvider2d::Role, PhMaterialProvider2d::Role))
      .property("drawingSize", &Drawing::drawingSize, &Drawing::setDrawingSize)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "What the places are numbers in: all of it fills the layer. 0 is "
            "the layer's pixels.")
      .property("clip", &Drawing::clip, &Drawing::setClip)
      .meta(PhMeta::Description, "Nothing is seen outside of the layer.")
      .property("font", &Drawing::font, &Drawing::setFont)
      .meta(PhMeta::Description, "With none, one that the machine has.")
      .property("takesPointer", &Drawing::takesPointer,
                &Drawing::setTakesPointer)
      .meta(PhMeta::Description,
            "A press on the layer is for the scripts on it and for Touch, and "
            "not for what is under it.")
      .readOnlyProperty("status", &Drawing::status)
      .readOnlyProperty("count", &Drawing::count)
      .meta(PhMeta::EditorVisible, false)
      .method("clear", &Drawing::clear)
      .method("place", &Drawing::place)
      .params({"at", "turn", "scale"})
      .defaults({0.0, 1.0})
      .meta(PhMeta::Description,
            "What is drawn from here on is about this place, until the next "
            "one or clear.")
      .method("line", &Drawing::line)
      .params({"start", "end", "color", "width"})
      .defaults({1.0})
      .method("lines", &Drawing::linesOfList)
      .params({"points", "color", "width", "closed", "smooth", "dash", "gap",
               "dashOffset", "start", "end"})
      .defaults({1.0, false, false, 0.0, 0.0, 0.0, 0.0, 1.0})
      .meta(PhMeta::Description,
            "A line through the points, or a smooth curve. With dash and gap, "
            "how long each piece and each hole is, it is dashed. start and end "
            "are the part of its length that is seen, 0 to 1.")
      .method("rect", &Drawing::rect)
      .params({"corner", "size", "color", "lineWidth", "radius"})
      .defaults({0.0, 0.0})
      .meta(PhMeta::Description, "Filled with a line width of 0.")
      .method("circle", &Drawing::circle)
      .params({"center", "radius", "color", "lineWidth"})
      .defaults({0.0})
      .method("ellipse", &Drawing::ellipse)
      .params({"center", "size", "color", "lineWidth", "turn"})
      .defaults({0.0, 0.0})
      .method("arc", &Drawing::arc)
      .params({"center", "radius", "start", "end", "color", "lineWidth"})
      .defaults({0.0})
      .meta(PhMeta::Description,
            "In degrees clockwise, 0 to the right. Without a line width a "
            "slice, up to the center.")
      .method("polygon", &Drawing::polygonOfList)
      .params({"points", "color"})
      .method("text", &Drawing::text)
      .params({"text", "at", "height", "color", "align"})
      .defaults({static_cast<int>(PhTextAlign::Left)})
      .meta(PhMeta::Description,
            "The place is half way up the text, and where it is aligned to.");
}
