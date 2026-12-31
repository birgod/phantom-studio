#pragma once

#include "core/PhGradient.hpp"
#include "core/PhVectorPath.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhDrawing.hpp"
#include "render/PhShape2d.hpp"
#include "render/PhVectorShape2d.hpp"
#include "resource/texture/PhImageTextureResource.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/components/PhShapeLayerComponent.hpp"
#include "scene/composite/components/PhShapeProvider2d.hpp"
#include "scene/composite/components/PhVectorShapeMaterial2d.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <type_traits>
#include <utility>

// What a PhShapeLayerComponent, and the fills and lines beside it, are made of.

// The outline that all of them are of, as it is now. A soft edge is one of the
// outline, and so of every fill.
class PhShapeOutline {
public:
  const PhVectorPath &path() const { return _path; }
  // Of the layer, whose (0, 0)-(1, 1) the path is in.
  const PhVector2f &size() const { return _size; }
  bool hasInside() const { return _inside; }
  bool isCurved() const { return _curved; }
  // Another number for every path there has been, of whichever shape.
  uint64_t revision() const { return _revision; }

  void setSize(const PhVector2f &size) { _size = size; }
  void set(PhVectorPath path, bool inside);
  // The edge of that path as `fade` says; hard where it is not `soft`.
  void setEdge(const PhVectorShape2d &fade, bool soft);

  // How opaque a soft fill is, as a picture on a rectangle; none where the edge
  // is hard.
  PhTextureResource *coverage() const { return _coverage; }
  const PhShape2d &covered() const { return _covered; }
  // From that picture's places to the layer's.
  const PhVectorTransform &places() const { return _places; }

  float fadeGamma = 1.0f;

private:
  PhVectorPath _path;
  PhVector2f _size{0.0f, 0.0f};
  bool _inside = true;
  bool _curved = false;
  uint64_t _revision = 0;
  PhImageTextureResource _picture{PhTextureWrap::ClampToEdge};
  PhTextureResource *_coverage = nullptr;
  PhShape2d _covered;
  PhVectorTransform _places = PhVectorTransforms::kIdentity;
};

// One colour or a gradient. What sets something says whether it is another now.
class PhShapePaint {
public:
  using Fill = PhShapeLayerComponent::Fill;
  using Spread = PhShapeLayerComponent::Spread;

  explicit PhShapePaint(const PhColor &color) { material.fillColor = color; }

  Fill fill() const { return _fill; }
  // A gradient that is where it usually is goes to where the other one is.
  bool setFill(Fill fill);
  bool hasGradient() const { return _fill == Fill::Linear || isRound(); }
  // It goes round a place, or out from it.
  bool isRound() const {
    return _fill == Fill::Radial || _fill == Fill::Angular;
  }
  // It has ends, past which it is to go on somehow.
  bool hasEnds() const {
    return _fill == Fill::Linear || _fill == Fill::Radial;
  }
  const PhColor &color() const { return material.fillColor; }
  bool setColor(const PhColor &color);
  float opacity() const { return material.opacity; }
  bool setOpacity(float opacity);
  const PhGradient &gradient() const { return _gradient; }
  bool setGradient(const PhGradient &gradient);
  const PhVector2f &start() const { return _ends.start; }
  bool setStart(const PhVector2f &at) { return setPlace(_ends.start, at); }
  const PhVector2f &end() const { return _ends.end; }
  bool setEnd(const PhVector2f &at) { return setPlace(_ends.end, at); }
  const PhVector2f &focus() const { return _focus; }
  bool setFocus(const PhVector2f &at) { return setPlace(_focus, at); }
  float aspect() const { return _aspect; }
  bool setAspect(float aspect);
  Spread spread() const { return _spread; }
  bool setSpread(Spread spread);
  float offset() const { return _offset; }
  bool setOffset(float offset);

  // Brings the material up to date for a layer of that size.
  void update(const PhVector2f &size);

  PhVectorShapeMaterial2d material;

private:
  struct Ends {
    PhVector2f start, end;
  };
  static Ends usualEnds(Fill fill);
  bool setPlace(PhVector2f &place, const PhVector2f &at);

  Fill _fill = Fill::Solid;
  PhGradient _gradient{{{0.0f, PhColor(1.0f, 1.0f, 1.0f, 1.0f)},
                        {1.0f, PhColor(0.0f, 0.0f, 0.0f, 1.0f)}}};
  Ends _ends = usualEnds(Fill::Linear);
  PhVector2f _focus{0.0f, 0.0f};
  float _aspect = 1.0f;
  Spread _spread = Spread::Pad;
  float _offset = 0.0f;
  bool _changed = true;
  PhVector2f _size{0.0f, 0.0f}; // it was made for
};

// What is inside of the outline.
class PhShapeFillPart {
public:
  explicit PhShapeFillPart(const PhColor &color) : paint(color) {}

  PhShapePaint paint;

  bool isSeen(const PhShapeOutline &outline) const {
    return paint.fill() != PhShapePaint::Fill::None && outline.hasInside();
  }
  void update(const PhShapeOutline &outline);
  // Empty where nothing is seen, and before it was brought up to date.
  const PhShape2d *shape(const PhShapeOutline &outline);
  void draw(PhVectorCanvas2d &canvas, const PhShapeOutline &outline,
            const PhVectorTransform &places,
            const PhShapeProvider2d::Look &look) const;

private:
  uint64_t _revision = 0; // of the outline it is of
  PhShape2d _mesh;
  bool _meshed = false;
  PhVector2f _meshedFor{0.0f, 0.0f}; // the size its curves are cut for
};

// A line along the outline, in pixels of the layer. What sets something says
// whether it is another now; a number that is none is not taken.
class PhShapeLinePart {
public:
  using Cap = PhShapeLayerComponent::Cap;
  using Join = PhShapeLayerComponent::Join;

  PhShapeLinePart(const PhColor &color, float width) : paint(color) {
    _pen.width = width;
  }

  PhShapePaint paint;

  float width() const { return _pen.width; }
  bool setWidth(float width) { return take(_pen.width, width, 0.0f); }
  Cap cap() const { return _cap; }
  bool setCap(Cap cap) { return take(_cap, cap); }
  Join join() const { return _join; }
  bool setJoin(Join join) { return take(_join, join); }
  float miterLimit() const { return _miterLimit; }
  bool setMiterLimit(float limit) { return take(_miterLimit, limit, 1.0f); }
  float dash() const { return _pen.dash; }
  bool setDash(float length) { return take(_pen.dash, length, 0.0f); }
  float gap() const { return _pen.gap; }
  bool setGap(float length) { return take(_pen.gap, length, 0.0f); }
  float dashOffset() const { return _pen.dashOffset; }
  bool setDashOffset(float length) { return take(_pen.dashOffset, length); }
  float from() const { return _pen.from; }
  bool setFrom(float at) { return take(_pen.from, at); }
  float to() const { return _pen.to; }
  bool setTo(float at) { return take(_pen.to, at); }

  bool isSeen() const {
    return _pen.width > 0.0f && paint.fill() != PhShapePaint::Fill::None;
  }
  // True where it is another line to draw.
  bool update(const PhShapeOutline &outline);
  const PhShape2d *shape(const PhShapeOutline &outline);
  void draw(PhVectorCanvas2d &canvas, const PhShapeOutline &outline,
            const PhVectorTransform &places,
            const PhShapeProvider2d::Look &look) const;

private:
  template <typename Value> bool take(Value &field, Value value) {
    if (field == value)
      return false;
    if constexpr (std::is_floating_point_v<Value>)
      if (!std::isfinite(value))
        return false;
    field = value;
    _changed = true;
    return true;
  }
  bool take(float &field, float value, float least) {
    return std::isfinite(value) && take(field, value < least ? least : value);
  }
  bool isOf(const PhShapeOutline &outline) const {
    return _revision == outline.revision() && _size == outline.size();
  }
  PhVectorPen penOf(bool flat) const;
  void cut(const PhShapeOutline &outline);

  PhDrawing::Pen _pen;
  Cap _cap = Cap::Auto;
  Join _join = Join::Miter;
  float _miterLimit = 4.0f;
  bool _changed = true;
  uint64_t _revision = 0; // of the outline it is of, and its size
  PhVector2f _size{0.0f, 0.0f};
  // In pixels of the layer, what has round ends and what has flat ones.
  std::array<PhVectorPath, 2> _pieces;
  PhShape2d _mesh;
  bool _meshed = false;
};

// The properties that say where the gradient of a fill or a line is, on the
// type of what has one: what they are called, and what they are.
template <typename T> struct PhShapeGradientOf {
  template <typename Value, typename Given = Value> struct Property {
    const char *name;
    Value (T::*get)() const;
    void (T::*set)(Given);
  };
  using Place = Property<PhVector2f, const PhVector2f &>;
  using Flag = std::pair<const char *, bool (T::*)() const>;

  const char *fill; // says whether there is one
  const char *has = "hasGradient";
  Flag isRound{"isGradientRound", &T::isGradientRound};
  Flag hasEnds{"hasGradientEnds", &T::hasGradientEnds};
  Place start{"gradientStart", &T::gradientStart, &T::setGradientStart};
  Place end{"gradientEnd", &T::gradientEnd, &T::setGradientEnd};
  Place focus{"gradientFocus", &T::gradientFocus, &T::setGradientFocus};
  Property<float> aspect{"gradientAspect", &T::gradientAspect,
                         &T::setGradientAspect};
  Property<PhShapePaint::Spread> spread{"gradientSpread", &T::gradientSpread,
                                        &T::setGradientSpread};
  Property<float> offset{"gradientOffset", &T::gradientOffset,
                         &T::setGradientOffset};
};
template <typename T>
void phRegisterShapeGradient(PhType<T> &type, const PhShapeGradientOf<T> &of) {
  type.readOnlyProperty(of.isRound.first, of.isRound.second)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty(of.hasEnds.first, of.hasEnds.second)
      .meta(PhMeta::EditorVisible, false)
      .property(of.start.name, of.start.get, of.start.set)
      .meta(PhMeta::EditorVisibleWhen, of.has)
      .meta(PhMeta::Description,
            "Where the gradient begins, or the middle of a radial or an "
            "angular one: 0 to 1 across the layer and up.")
      .property(of.end.name, of.end.get, of.end.set)
      .meta(PhMeta::EditorVisibleWhen, of.has)
      .meta(PhMeta::Description,
            "Where the gradient ends, or a place on the rim of a radial one. "
            "An angular one begins on the way there and goes round as a clock "
            "does.")
      .property(of.focus.name, of.focus.get, of.focus.set)
      .meta(PhMeta::EditorVisibleWhen, of.fill)
      .meta(PhMeta::EditorVisibleEquals, PhShapePaint::Fill::Radial)
      .meta(PhMeta::Description,
            "Where the colours of a radial one start, from its middle on: 1 "
            "is its rim, to the right the way to its end. Off the middle it is "
            "lit from one side.")
      .property(of.aspect.name, of.aspect.get, of.aspect.set)
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::EditorVisibleWhen, of.isRound.first)
      .meta(PhMeta::Description,
            "How far it reaches to its sides, where 1 is as far as to its end: "
            "anything else makes an ellipse of the circle.")
      .property(of.spread.name, of.spread.get, of.spread.set)
      .meta(PhMeta::EditorVisibleWhen, of.hasEnds.first)
      .meta(PhMeta::Description,
            "Past its ends: Pad holds the last colour, Reflect goes to and "
            "fro, Repeat begins anew.")
      .property(of.offset.name, of.offset.get, of.offset.set)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::EditorVisibleWhen, of.has)
      .meta(PhMeta::Description,
            "How far the colours are moved on, 1 being as far as the gradient "
            "goes or once around. A changing one has them flow, on and on "
            "where they repeat or reflect.");
}
// The properties of a fill, on the type of what has one.
template <typename T> void phRegisterShapeFill(PhType<T> &type) {
  using Fill = PhShapePaint::Fill;
  type.readOnlyProperty("hasGradient", &T::hasGradient)
      .meta(PhMeta::EditorVisible, false)
      .property("fill", &T::fill, &T::setFill)
      .property("fillColor", &T::fillColor, &T::setFillColor)
      .meta(PhMeta::EditorVisibleWhen, "fill")
      .meta(PhMeta::EditorVisibleEquals, Fill::Solid)
      .property("fillGradient", &T::fillGradient, &T::setFillGradient)
      .meta(PhMeta::EditorVisibleWhen, "hasGradient")
      .property("fillOpacity", &T::fillOpacity, &T::setFillOpacity)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Description,
            "Of the fill alone, whichever it is: the lines stay as they are.");
  phRegisterShapeGradient(type, {"fill"});
}
// Those of a line, but for its width and colour.
template <typename T> void phRegisterShapeLine(PhType<T> &type) {
  type.property("lineCap", &T::lineCap, &T::setLineCap)
      .meta(PhMeta::Description,
            "The ends of the line. Auto is round there, and flat at the ends "
            "of dashes.")
      .property("lineJoin", &T::lineJoin, &T::setLineJoin)
      .property("miterLimit", &T::miterLimit, &T::setMiterLimit)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::EditorVisibleWhen, "lineJoin")
      .meta(PhMeta::EditorVisibleEquals, PhShapeLinePart::Join::Miter)
      .meta(PhMeta::Description,
            "How far a pointed corner may reach out, in widths of the line. "
            "Sharper ones are cut off.")
      .property("dash", &T::dash, &T::setDash)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "How long each piece of a dashed line is, in pixels. 0 is one "
            "line. A changing dashOffset has it run.")
      .property("gap", &T::gap, &T::setGap)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "How much is left out between two pieces, in pixels. 0 is one "
            "line.")
      .property("dashOffset", &T::dashOffset, &T::setDashOffset)
      .property("lineStart", &T::lineStart, &T::setLineStart)
      .meta(PhMeta::Description,
            "Where the line begins, as a part of its length: 0 to 1.")
      .property("lineEnd", &T::lineEnd, &T::setLineEnd)
      .meta(PhMeta::Description,
            "Where the line ends, as a part of its length: 0 to 1. Around a "
            "closed outline it may go on past 1.");
}
