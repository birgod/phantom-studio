#include "codec/vector/PhSvg.hpp"

#include "codec/vector/PhSvgSource.hpp"
#include "codec/vector/PhSvgValues.hpp"
#include "core/PhString.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <numbers>
#include <optional>
#include <set>
#include <unordered_map>
#include <utility>

namespace {

using namespace PhSvgValues;
using PhVectorTransforms::joined;
using PhVectorTransforms::kIdentity;
using Xml = pugi::xml_node;
using Node = PhVectorDocument::Node;
using Clip = PhVectorDocument::Clip;
using Mask = PhVectorDocument::Mask;
using Paint = PhVectorDocument::Paint;
using Bounds = PhVectorPath::Bounds;

// Copies of copies of copies grow without end: elements, and the points,
// stops and letters of paths in them.
constexpr size_t kMostElements = 1'000'000;
constexpr size_t kMostPoints = 16'000'000;
constexpr size_t kMostClip = 1'000'000; // points of one clip, with its own
constexpr size_t kMostNested = 16;      // of what names another

// What `fill` and `stroke` say.
struct Brush {
  std::optional<PhColor> color;
  std::string gradient; // by its id, instead
};

// What an element has from those it is in, unless it says otherwise.
struct Style {
  Brush fill{PhColor(0.0f, 0.0f, 0.0f, 1.0f), {}};
  Brush stroke;
  float fillOpacity = 1.0f, strokeOpacity = 1.0f;
  PhColor color{0.0f, 0.0f, 0.0f, 1.0f}; // currentColor
  PhOutlines::Rule rule = PhOutlines::Rule::NonZero;
  PhOutlines::Rule clipRule = PhOutlines::Rule::NonZero;
  PhVectorPen pen;
  float fontSize = 16.0f;
  bool isVisible = true;
  PhVector2f view{0.0f, 0.0f}; // how large what per cent are of is
};

std::string_view attribute(const Xml &node, const char *name) {
  return node.attribute(name).value();
}

bool isNamed(const Xml &node, std::initializer_list<std::string_view> names) {
  return std::ranges::find(names, std::string_view(node.name())) != names.end();
}

std::optional<std::array<float, 4>> viewOf(const Xml &node) {
  const std::vector<float> n = numbers(attribute(node, "viewBox"));
  if (n.size() < 4 || !(n[2] > 0.0f) || !(n[3] > 0.0f))
    return std::nullopt;
  return std::array{n[0], n[1], n[2], n[3]};
}

PhVectorTransform transformOf(const Bounds &box) {
  return {box.most.x() - box.least.x(), 0.0f,          0.0f,
          box.most.y() - box.least.y(), box.least.x(), box.least.y()};
}

class Reader {
public:
  Reader(const PhSvgSource &source, PhSvg::Result &result)
      : _source(source), _result(result) {}

  void run() {
    const Xml root = _source.root();
    auto document = std::make_shared<PhVectorDocument>();
    PhVector2f &size = document->size;
    const auto view = viewOf(root);
    const auto side = [&](const char *name) {
      const std::string_view text = attribute(root, name);
      const auto value = length(text, {});
      return value && !text.ends_with('%') ? std::max(*value, 0.0f) : 0.0f;
    };
    size = {side("width"), side("height")};
    // One that is given goes with the other by how its view is.
    if (view) {
      if (!(size.x() > 0.0f))
        size.x() =
            size.y() > 0.0f ? size.y() * (*view)[2] / (*view)[3] : (*view)[2];
      if (!(size.y() > 0.0f))
        size.y() = size.x() * (*view)[3] / (*view)[2];
    }
    _page = view ? PhVector2f((*view)[2], (*view)[3]) : size;

    Style style;
    style.view = _page;
    Node &drawing = document->root;
    apply(root, style);
    children(root, style, drawing, 0);
    if (view) {
      drawing.transform =
          fitted(*view, size, attribute(root, "preserveAspectRatio"));
    } else if (!(size.x() > 0.0f) || !(size.y() > 0.0f)) {
      // As large as what is in it.
      if (const auto bounds = drawing.bounds(kIdentity))
        for (int axis = 0; axis < 2; ++axis)
          if (!(size[axis] > 0.0f)) {
            size[axis] = bounds->most[axis] - bounds->least[axis];
            drawing.transform[static_cast<size_t>(4 + axis)] =
                -bounds->least[axis];
          }
    }
    // Of all of it, and in the places of its view.
    finish(root, style, drawing);

    if (!(size.x() > 0.0f) || !(size.y() > 0.0f) || !std::isfinite(size.x()) ||
        !std::isfinite(size.y())) {
      _result.error = "There is nothing drawn in it.";
      return;
    }
    _result.document = std::move(document);
    _result.leftOut.assign(_leftOut.begin(), _leftOut.end());
    _result.notInPicture.assign(_notInPicture.begin(), _notInPicture.end());
  }

private:
  // ── Styles ─────────────────────────────────────────────────────────────

  static float diagonal(const PhVector2f &size) {
    return size.norm() / std::numbers::sqrt2_v<float>;
  }
  static std::optional<float> across(std::string_view text,
                                     const Style &style) {
    return length(text, {style.view.x(), style.fontSize});
  }
  static std::optional<float> down(std::string_view text, const Style &style) {
    return length(text, {style.view.y(), style.fontSize});
  }
  static std::optional<float> either(std::string_view text,
                                     const Style &style) {
    return length(text, {diagonal(style.view), style.fontSize});
  }

  void brush(std::string_view text, const Style &style, Brush &brush) {
    if (text.starts_with("url(")) {
      const std::string id(idIn(text));
      const Xml named = _source.byId(id);
      if (isNamed(named, {"linearGradient", "radialGradient"})) {
        brush = {std::nullopt, id};
        return;
      }
      if (isNamed(named, {"pattern"}))
        _leftOut.insert("patterns");
      // What stands in for it comes after it.
      const size_t end = text.find(')');
      brush = {end == text.npos ? std::nullopt : color(text.substr(end + 1)),
               {}};
      return;
    }
    if (text == "none" || text == "transparent")
      brush = {};
    else if (PhString::equalsIgnoreCase(text, "currentColor"))
      brush = {style.color, {}};
    else if (const auto plain = color(text))
      brush = {*plain, {}};
  }

  void apply(const Xml &node, Style &style) {
    // First what the others are measured in.
    if (const auto size = node.attribute("font-size"))
      if (const auto value =
              length(size.value(), {style.fontSize, style.fontSize}))
        style.fontSize = *value;
    if (const std::string_view own = attribute(node, "color");
        !PhString::equalsIgnoreCase(own, "currentColor"))
      if (const auto value = color(own))
        style.color = *value;

    for (const pugi::xml_attribute &each : node.attributes()) {
      const std::string_view name = each.name();
      const std::string_view value = PhString::trim(each.value());
      if (value == "inherit")
        continue;
      if (name == "fill") {
        brush(value, style, style.fill);
      } else if (name == "stroke") {
        brush(value, style, style.stroke);
      } else if (name == "fill-opacity") {
        style.fillOpacity = share(value).value_or(style.fillOpacity);
      } else if (name == "stroke-opacity") {
        style.strokeOpacity = share(value).value_or(style.strokeOpacity);
      } else if (name == "fill-rule" || name == "clip-rule") {
        (name == "fill-rule" ? style.rule : style.clipRule) =
            value == "evenodd" ? PhOutlines::Rule::EvenOdd
                               : PhOutlines::Rule::NonZero;
      } else if (name == "stroke-width") {
        style.pen.width = either(value, style).value_or(style.pen.width);
      } else if (name == "stroke-linecap") {
        style.pen.cap = value == "round"    ? PhOutlines::Pen::Cap::Round
                        : value == "square" ? PhOutlines::Pen::Cap::Square
                                            : PhOutlines::Pen::Cap::Butt;
      } else if (name == "stroke-linejoin") {
        style.pen.join = value == "round"   ? PhOutlines::Pen::Join::Round
                         : value == "bevel" ? PhOutlines::Pen::Join::Bevel
                                            : PhOutlines::Pen::Join::Miter;
      } else if (name == "stroke-miterlimit") {
        std::string_view rest = value;
        style.pen.miterLimit =
            std::max(takeNumber(rest).value_or(style.pen.miterLimit), 1.0f);
      } else if (name == "stroke-dasharray") {
        dashes(value, style);
      } else if (name == "stroke-dashoffset") {
        style.pen.dashOffset =
            either(value, style).value_or(style.pen.dashOffset);
      } else if (name == "visibility") {
        style.isVisible = value != "hidden" && value != "collapse";
      }
    }
  }

  static void dashes(std::string_view text, Style &style) {
    std::vector<float> &all = style.pen.dashes;
    all.clear();
    float sum = 0.0f;
    std::string spaced(text);
    std::ranges::replace(spaced, ',', ' ');
    for (const std::string_view part : parts(spaced, ' ')) {
      const auto value = either(part, style);
      // One that cannot be is a line without any.
      if (!value || *value < 0.0f) {
        all.clear();
        return;
      }
      all.push_back(*value);
      sum += *value;
    }
    if (!(sum > 0.0f))
      all.clear();
  }

  // Of an element that is drawn from elsewhere than where it is: what it has
  // from those it is in there.
  Style styleAt(const Xml &node) {
    std::vector<Xml> around;
    for (Xml each = node; each && each.type() == pugi::node_element;
         each = each.parent())
      around.push_back(each);
    Style style;
    style.view = _page;
    for (size_t i = around.size(); i-- > 0;)
      apply(around[i], style);
    return style;
  }

  // ── Elements ───────────────────────────────────────────────────────────

  bool isHidden(const Xml &node) const {
    return attribute(node, "display") == "none";
  }

  // False when there is no more of it to be had.
  bool take(size_t points) {
    if (_elements >= kMostElements || _points + points > kMostPoints) {
      _leftOut.insert("copies of copies");
      return false;
    }
    ++_elements;
    _points += points;
    return true;
  }

  void children(const Xml &node, const Style &style, Node &into, int depth) {
    for (const Xml &child : node.children())
      if (child.type() == pugi::node_element)
        element(child, style, into, depth + 1);
  }

  void element(const Xml &xml, const Style &around, Node &into, int depth) {
    if (depth > PhSvgSource::kDeepest || isHidden(xml))
      return;
    const std::string_view name = xml.name();
    if (name == "text" || name == "foreignObject" || name == "image") {
      _leftOut.insert(name == "image" ? "pictures" : "text");
      return;
    }
    const bool isGroup = name == "g" || name == "a" || name == "switch" ||
                         name == "svg" || name == "use";
    if (!isGroup && !isNamed(xml, {"path", "rect", "circle", "ellipse", "line",
                                   "polyline", "polygon"}))
      return;
    if (!take(attribute(xml, name == "path" ? "d" : "points").size() / 4))
      return;

    Style style = around;
    apply(xml, style);
    Node node;
    node.name = attribute(xml, "id");
    node.transform = transform(attribute(xml, "transform"));
    if (name == "svg") {
      viewport(xml, xml, style, node, depth);
    } else if (name == "use") {
      use(xml, style, node, depth);
    } else if (name == "switch") {
      // The first that needs nothing we might not have.
      for (const Xml &child : xml.children())
        if (child.type() == pugi::node_element &&
            !isNamed(child, {"foreignObject"}) &&
            !child.attribute("requiredExtensions")) {
          element(child, style, node, depth + 1);
          break;
        }
    } else if (isGroup) {
      children(xml, style, node, depth);
    } else {
      node.path = shape(xml, style);
      if (!style.isVisible || node.path.steps.empty())
        return;
      node.rule = _isClip ? style.clipRule : style.rule;
      if (!_isClip)
        paint(style, node);
    }
    if (node.children.empty() && node.path.steps.empty())
      return;
    finish(xml, style, node);
    into.children.push_back(std::move(node));
  }

  // What is done to all of an element, once it is there.
  void finish(const Xml &xml, const Style &style, Node &node) {
    node.clip = clip(xml, node);
    if (_isClip)
      return;
    node.opacity = share(attribute(xml, "opacity")).value_or(1.0f);
    mask(xml, node);
    filter(xml, style, node);
    if (const std::string_view blend = attribute(xml, "mix-blend-mode");
        !blend.empty() && blend != "normal")
      _leftOut.insert("blend modes");
  }

  // An <svg> within, or a <symbol>: its view, fitted into a place of the size
  // that `sized` says and cut off at its edges.
  void viewport(const Xml &xml, const Xml &sized, Style style, Node &node,
                int depth) {
    const auto side = [&](const char *name, float whole) {
      const auto own = length(attribute(sized, name), {whole, style.fontSize});
      const auto other = length(attribute(xml, name), {whole, style.fontSize});
      return own ? *own : other.value_or(whole);
    };
    const PhVector2f size(side("width", style.view.x()),
                          side("height", style.view.y()));
    // Of a use, its place has been seen to.
    if (sized == xml)
      node.transform =
          joined({1.0f, 0.0f, 0.0f, 1.0f,
                  across(attribute(xml, "x"), style).value_or(0.0f),
                  down(attribute(xml, "y"), style).value_or(0.0f)},
                 node.transform);
    if (!(size.x() > 0.0f) || !(size.y() > 0.0f))
      return;
    Node inner;
    if (const auto view = viewOf(xml)) {
      inner.transform =
          fitted(*view, size, attribute(xml, "preserveAspectRatio"));
      style.view = {(*view)[2], (*view)[3]};
    } else {
      style.view = size;
    }
    children(xml, style, inner, depth);
    if (inner.children.empty())
      return;
    if (const std::string_view overflow = attribute(xml, "overflow");
        overflow != "visible" && overflow != "auto") {
      // Most have nothing beyond them, and need no cutting.
      const auto bounds = inner.bounds(inner.transform);
      const float slack = std::max(size.x(), size.y()) * 1e-3f;
      if (hasStrokes(inner) ||
          (bounds &&
           (bounds->least.x() < -slack || bounds->least.y() < -slack ||
            bounds->most.x() > size.x() + slack ||
            bounds->most.y() > size.y() + slack)))
        node.clip = rectangle(0.0f, 0.0f, size.x(), size.y());
    }
    node.children.push_back(std::move(inner));
  }

  static bool hasStrokes(const Node &node) {
    return node.stroke || std::ranges::any_of(node.children, hasStrokes);
  }

  static std::shared_ptr<const Clip> rectangle(float x, float y, float width,
                                               float height) {
    auto clip = std::make_shared<Clip>();
    clip->parts.push_back({PhVectorPath::rect(x, y, width, height)});
    return clip;
  }

  void use(const Xml &xml, const Style &style, Node &node, int depth) {
    const Xml target = _source.linked(xml);
    if (!target || _open.size() >= kMostNested || isOpen(target))
      return;
    node.transform = joined({1.0f, 0.0f, 0.0f, 1.0f,
                             across(attribute(xml, "x"), style).value_or(0.0f),
                             down(attribute(xml, "y"), style).value_or(0.0f)},
                            node.transform);
    _open.push_back(target);
    if (isNamed(target, {"symbol", "svg"})) {
      if (!isHidden(target) && take(0)) {
        Style own = style;
        apply(target, own);
        Node inner;
        viewport(target, xml, own, inner, depth + 1);
        if (!inner.children.empty())
          node.children.push_back(std::move(inner));
      }
    } else {
      element(target, style, node, depth + 1);
    }
    _open.pop_back();
  }

  bool isOpen(const Xml &node) const {
    return std::ranges::find(_open, node) != _open.end();
  }

  static PhVectorPath shape(const Xml &xml, const Style &style) {
    const auto x = [&](const char *name) {
      return across(attribute(xml, name), style);
    };
    const auto y = [&](const char *name) {
      return down(attribute(xml, name), style);
    };
    const std::string_view name = xml.name();
    if (name == "path")
      return path(attribute(xml, "d"));
    if (name == "line")
      return PhVectorPath()
          .moveTo({x("x1").value_or(0.0f), y("y1").value_or(0.0f)})
          .lineTo({x("x2").value_or(0.0f), y("y2").value_or(0.0f)});
    if (name == "polyline" || name == "polygon") {
      PhVectorPath path;
      const std::vector<float> n = numbers(attribute(xml, "points"));
      for (size_t i = 0; i + 1 < n.size(); i += 2) {
        if (i == 0)
          path.moveTo({n[i], n[i + 1]});
        else
          path.lineTo({n[i], n[i + 1]});
      }
      if (name == "polygon" && !path.steps.empty())
        path.close();
      return path;
    }
    // A radius that is not given is as the other one.
    auto rx = x("rx"), ry = y("ry");
    if (name == "circle") {
      rx = ry = either(attribute(xml, "r"), style);
    } else {
      if (!rx)
        rx = ry;
      if (!ry)
        ry = rx;
    }
    const float a = std::abs(rx.value_or(0.0f)),
                b = std::abs(ry.value_or(0.0f));
    if (name != "rect") {
      if (!(a > 0.0f) || !(b > 0.0f))
        return {};
      return PhVectorPath::ellipse(
          {x("cx").value_or(0.0f), y("cy").value_or(0.0f)}, {a, b});
    }
    const float left = x("x").value_or(0.0f), top = y("y").value_or(0.0f);
    const float width = x("width").value_or(0.0f),
                height = y("height").value_or(0.0f);
    if (!(width > 0.0f) || !(height > 0.0f))
      return {};
    const float w = std::min(a, width * 0.5f), h = std::min(b, height * 0.5f);
    if (!(w > 0.0f) || !(h > 0.0f))
      return PhVectorPath::rect(left, top, width, height);
    constexpr float k = 1.0f - 0.5522847498f; // of a radius, to its handle
    const float right = left + width, bottom = top + height;
    PhVectorPath path;
    path.moveTo({left + w, top})
        .lineTo({right - w, top})
        .cubicTo({right - w * k, top}, {right, top + h * k}, {right, top + h})
        .lineTo({right, bottom - h})
        .cubicTo({right, bottom - h * k}, {right - w * k, bottom},
                 {right - w, bottom})
        .lineTo({left + w, bottom})
        .cubicTo({left + w * k, bottom}, {left, bottom - h * k},
                 {left, bottom - h})
        .lineTo({left, top + h})
        .cubicTo({left, top + h * k}, {left + w * k, top}, {left + w, top})
        .close();
    return path;
  }

  // ── Paints ─────────────────────────────────────────────────────────────

  void paint(const Style &style, Node &node) {
    const auto of = [&](const Brush &brush,
                        float opacity) -> std::optional<Paint> {
      std::optional<Paint> paint;
      if (brush.color) {
        paint.emplace().color = *brush.color;
      } else if (!brush.gradient.empty()) {
        paint = gradient(brush.gradient, style, node);
      }
      if (!paint)
        return std::nullopt;
      paint->color.a *= opacity;
      for (PhVectorPaint::Stop &stop : paint->stops)
        stop.color.a *= opacity;
      return paint;
    };
    node.fill = of(style.fill, style.fillOpacity);
    if (style.pen.width > 0.0f)
      node.stroke = of(style.stroke, style.strokeOpacity);
    if (node.stroke)
      node.pen = style.pen;
  }

  // Of a gradient, or of the ones it takes from what it does not say.
  std::string_view inGradient(Xml node, const char *name) const {
    for (size_t i = 0; node && i < kMostNested; ++i) {
      if (const auto value = node.attribute(name))
        return PhString::trim(value.value());
      node = _source.linked(node);
    }
    return {};
  }

  std::vector<PhVectorPaint::Stop> stopsOf(Xml node) {
    for (size_t i = 0; node && i < kMostNested && !node.child("stop"); ++i)
      node = _source.linked(node);
    std::vector<PhVectorPaint::Stop> stops;
    if (!node)
      return stops;
    PhColor current = styleAt(node).color;
    for (const Xml &each : node.children("stop")) {
      PhVectorPaint::Stop stop;
      // None is before the one before it.
      stop.at = std::max(share(attribute(each, "offset")).value_or(0.0f),
                         stops.empty() ? 0.0f : stops.back().at);
      const std::string_view text = attribute(each, "stop-color");
      if (PhString::equalsIgnoreCase(text, "currentColor"))
        stop.color = color(attribute(each, "color")).value_or(current);
      else if (text == "transparent")
        stop.color = {0.0f, 0.0f, 0.0f, 0.0f};
      else
        stop.color = color(text).value_or(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
      stop.color.a *= share(attribute(each, "stop-opacity")).value_or(1.0f);
      stops.push_back(stop);
    }
    return stops;
  }

  std::optional<Paint> gradient(const std::string &id, const Style &style,
                                const Node &node) {
    const Xml xml = _source.byId(id);
    auto known = _stops.find(id);
    if (known == _stops.end())
      known = _stops.emplace(id, stopsOf(xml)).first;
    const auto &stops = known->second;
    if (stops.empty() || _points + stops.size() > kMostPoints)
      return std::nullopt;
    _points += stops.size();

    Paint paint;
    paint.color = stops.back().color; // where it is no gradient after all
    if (stops.size() == 1)
      return paint;
    const bool isOwn = inGradient(xml, "gradientUnits") == "userSpaceOnUse";
    const PhVector2f whole = isOwn ? style.view : PhVector2f(1.0f, 1.0f);
    const auto at = [&](const char *name, float of, float otherwise) {
      return length(inGradient(xml, name), {of, style.fontSize})
          .value_or(otherwise * of);
    };
    // From the gradient to where it lies.
    PhVectorTransform places;
    if (isNamed(xml, {"linearGradient"})) {
      const float x = at("x1", whole.x(), 0.0f), y = at("y1", whole.y(), 0.0f);
      const float dx = at("x2", whole.x(), 1.0f) - x,
                  dy = at("y2", whole.y(), 0.0f) - y;
      places = {dx, dy, -dy, dx, x, y};
      paint.kind = PhVectorPaint::Kind::Linear;
    } else {
      const float r = at("r", diagonal(whole), 0.5f);
      const float x = at("cx", whole.x(), 0.5f), y = at("cy", whole.y(), 0.5f);
      places = {r, 0.0f, 0.0f, r, x, y};
      paint.kind = PhVectorPaint::Kind::Radial;
      if (r > 0.0f) {
        const auto from = [&](const char *name, float middle, float of) {
          const std::string_view text = inGradient(xml, name);
          return text.empty() ? 0.0f : (at(name, of, 0.0f) - middle) / r;
        };
        paint.focal = {from("fx", x, whole.x()), from("fy", y, whole.y())};
        // Nearer to the edge there would be no colours on one side.
        if (const float off = paint.focal.norm(); off > 0.99f)
          paint.focal = paint.focal * (0.99f / off);
        paint.focalRadius =
            std::clamp(at("fr", diagonal(whole), 0.0f) / r, 0.0f, 0.99f);
      }
    }
    places = joined(places, transform(inGradient(xml, "gradientTransform")));
    if (!isOwn) {
      auto box = node.bounds(kIdentity);
      if (!box)
        return std::nullopt;
      // A line has a side of no length, and a gradient along the other.
      const PhVector2f size(box->most - box->least);
      const float most = std::max(size.x(), size.y());
      for (int axis = 0; axis < 2; ++axis)
        if (!(size[axis] > most * 1e-6f))
          box->most[axis] = box->least[axis] + most;
      places = joined(places, transformOf(*box));
    }
    const auto back = PhVectorTransforms::inverted(places);
    if (!back || !std::ranges::all_of(
                     *back, [](float each) { return std::isfinite(each); })) {
      paint.kind = PhVectorPaint::Kind::Solid;
      return paint;
    }
    paint.toGradient = *back;
    paint.stops = stops;
    const std::string_view spread = inGradient(xml, "spreadMethod");
    paint.spread = spread == "reflect"  ? PhVectorPaint::Spread::Reflect
                   : spread == "repeat" ? PhVectorPaint::Spread::Repeat
                                        : PhVectorPaint::Spread::Pad;
    return paint;
  }

  // ── What is cut out ────────────────────────────────────────────────────

  std::shared_ptr<const Clip> clip(const Xml &xml, const Node &node) {
    const std::string_view text = attribute(xml, "clip-path");
    if (!text.starts_with("url("))
      return node.clip;
    const Xml named = _source.byId(idIn(text));
    if (!isNamed(named, {"clipPath"}))
      return node.clip;
    const auto [made, cost] = clipOf(named, node);
    if (!made) {
      _leftOut.insert("clipping");
      return node.clip;
    }
    if (!node.clip)
      return made;
    // Its own edges as well.
    auto both = std::make_shared<Clip>(*node.clip);
    both->also = made;
    return both;
  }

  // With how many points it takes to work out. Null where it is none we can
  // cut with.
  using Costly = std::pair<std::shared_ptr<const Clip>, size_t>;
  Costly clipOf(const Xml &xml, const Node &node) {
    const bool isOwn = attribute(xml, "clipPathUnits") != "objectBoundingBox";
    if (isOwn)
      if (const auto known = _clips.find(xml.hash_value());
          known != _clips.end())
        return known->second;
    if (_open.size() >= kMostNested || isOpen(xml))
      return {};

    PhVectorTransform places = transform(attribute(xml, "transform"));
    if (!isOwn) {
      const auto box = node.bounds(kIdentity);
      places = joined(places, box ? transformOf(*box) : kIdentity);
    }
    Node drawn;
    const bool wasClip = std::exchange(_isClip, true);
    _open.push_back(xml);
    children(xml, styleAt(xml), drawn, 0);
    auto made = std::make_shared<Clip>();
    size_t cost = 1;
    collect(drawn, places, nullptr, *made, cost);
    const bool isRead = !made->parts.empty() || !xml.child("text");
    if (const std::string_view also = attribute(xml, "clip-path");
        also.starts_with("url("))
      if (const Xml other = _source.byId(idIn(also));
          isNamed(other, {"clipPath"})) {
        const auto [clip, more] = clipOf(other, node);
        made->also = clip;
        cost += more;
      }
    _open.pop_back();
    _isClip = wasClip;
    Costly result{isRead && cost < kMostClip ? made : nullptr, cost};
    if (isOwn)
      _clips.emplace(xml.hash_value(), result);
    return result;
  }

  // The shapes of a clip, one beside the other.
  void collect(Node &node, const PhVectorTransform &around,
               std::shared_ptr<const Clip> within, Clip &into, size_t &cost) {
    if (cost >= kMostClip)
      return;
    const PhVectorTransform m = joined(node.transform, around);
    if (within && node.transform != kIdentity)
      cost += within->pointCount(); // it is copied
    if (node.clip) {
      cost += node.clip->pointCount();
      // Where a group and what is in it are both cut, the group's own places
      // are others: its clip is taken along to the shape's.
      if (within) {
        auto both = std::make_shared<Clip>(*node.clip);
        both->also = moved(within, node.transform);
        within = both;
      } else {
        within = node.clip;
      }
    } else if (within) {
      within = moved(within, node.transform);
    }
    for (Node &child : node.children)
      collect(child, m, within, into, cost);
    if (node.path.steps.empty())
      return;
    cost += node.path.points.size() + 1;
    if (cost < kMostClip)
      into.parts.push_back({std::move(node.path), m, node.rule, within});
  }

  // The same clip in the places of what `transform` takes to its own.
  static std::shared_ptr<const Clip> moved(std::shared_ptr<const Clip> clip,
                                           const PhVectorTransform &transform) {
    if (transform == kIdentity)
      return clip;
    const auto back = PhVectorTransforms::inverted(transform);
    if (!back)
      return clip;
    auto result = std::make_shared<Clip>(*clip);
    for (Clip::Part &part : result->parts)
      part.transform = joined(part.transform, *back);
    if (result->also)
      result->also = moved(result->also, transform);
    return result;
  }

  // ── Masks and filters ──────────────────────────────────────────────────

  // Where a mask or a filter ends, a tenth beyond what it is on if it does not
  // say.
  static constexpr std::array kRegion = {"x", "y", "width", "height"};
  static std::shared_ptr<const Clip> region(const Xml &xml, bool isOwn,
                                            const Style &style,
                                            const PhVectorTransform &toBox) {
    const PhVector2f whole = isOwn ? style.view : PhVector2f(1.0f, 1.0f);
    const auto at = [&](size_t i, float of, float otherwise) {
      return length(attribute(xml, kRegion[i]), {of, style.fontSize})
          .value_or(otherwise * of);
    };
    auto clip = std::make_shared<Clip>();
    clip->parts.push_back(
        {PhVectorPath::rect(at(0, whole.x(), -0.1f), at(1, whole.y(), -0.1f),
                            at(2, whole.x(), 1.2f), at(3, whole.y(), 1.2f))});
    if (!isOwn)
      clip->parts.front().transform = toBox;
    return clip;
  }

  void mask(const Xml &xml, Node &node) {
    const std::string_view text = attribute(xml, "mask");
    if (!text.starts_with("url("))
      return;
    const Xml named = _source.byId(idIn(text));
    if (!isNamed(named, {"mask"}))
      return;
    // One that fades all alike, as Cairo writes an opacity, is one.
    if (const float even = evenMask(named); even >= 0.0f) {
      node.opacity *= even;
      return;
    }
    if (_open.size() >= kMostNested || isOpen(named)) {
      _leftOut.insert("masks");
      return;
    }
    _notInPicture.insert("masks");
    const bool isOwnContent =
        attribute(named, "maskContentUnits") != "objectBoundingBox";
    const bool isOwnRegion = attribute(named, "maskUnits") == "userSpaceOnUse";
    const bool hasRegion = std::ranges::any_of(kRegion, [&](const char *each) {
      return static_cast<bool>(named.attribute(each));
    });
    const bool isShared = isOwnContent && (isOwnRegion || !hasRegion);
    if (isShared)
      if (const auto known = _masks.find(named.hash_value());
          known != _masks.end()) {
        node.mask = known->second;
        return;
      }

    const auto box = node.bounds(kIdentity);
    const PhVectorTransform toBox = box ? transformOf(*box) : kIdentity;
    const Style style = styleAt(named);
    Node content;
    _open.push_back(named);
    children(named, style, content, 0);
    _open.pop_back();
    if (!isOwnContent)
      content.transform = toBox;
    Node all;
    if (hasRegion)
      all.clip = region(named, isOwnRegion, style, toBox);
    all.children.push_back(std::move(content));
    auto made = std::make_shared<Mask>();
    made->byOpacity =
        attribute(named, "mask-type") == "alpha" || isAlphaOnly(named);
    made->content = std::make_shared<const Node>(std::move(all));
    if (isShared)
      _masks.emplace(named.hash_value(), made);
    node.mask = std::move(made);
  }

  // How much a mask leaves of everything on the page, or -1 where it is not
  // the same everywhere: one shape over all of it, whose opacity counts (a
  // filter that makes it so) or its white.
  float evenMask(Xml node) const {
    float opacity = 1.0f;
    bool byOpacity = attribute(node, "mask-type") == "alpha";
    for (size_t i = 0; i < kMostNested; ++i) {
      Xml only;
      for (const Xml &child : node.children())
        if (child.type() == pugi::node_element) {
          if (only)
            return -1.0f;
          only = child;
        }
      if (!only || only.attribute("transform") || only.attribute("mask") ||
          only.attribute("clip-path") || isHidden(only))
        return -1.0f;
      node = only;
      opacity *= share(attribute(node, "opacity")).value_or(1.0f);
      if (node.attribute("filter")) {
        if (!makesAlpha(node))
          return -1.0f;
        byOpacity = true;
      }
      if (const std::string_view name = node.name(); name == "rect") {
        const auto from = [&](const char *side) {
          return length(attribute(node, side), {}).value_or(0.0f);
        };
        const auto isOver = [&](const char *side, float whole) {
          return length(attribute(node, side), {whole}).value_or(0.0f) >= whole;
        };
        if (from("x") > 0.0f || from("y") > 0.0f || node.attribute("rx") ||
            node.attribute("ry") || !isOver("width", _page.x()) ||
            !isOver("height", _page.y()))
          return -1.0f;
        break;
      } else if (name == "path") {
        // The same rectangle, as a tool that shortens files writes it.
        const std::string_view line = attribute(node, "d");
        const std::string width = std::format("{}", _page.x()),
                          height = std::format("{}", _page.y());
        if (line != "M0 0h" + width + "v" + height + "H0z" &&
            line != "M0 0h" + width + "v" + height + "H0V0z")
          return -1.0f;
        break;
      } else if (name != "g") {
        return -1.0f;
      }
    }
    opacity *= share(attribute(node, "fill-opacity")).value_or(1.0f);
    const auto fill = color(attribute(node, "fill"));
    if (!byOpacity &&
        (!fill || fill->r < 1.0f || fill->g < 1.0f || fill->b < 1.0f))
      return -1.0f;
    return byOpacity || !fill ? opacity : opacity * fill->a;
  }

  // Whether the filter of an element makes white of whatever is there, for a
  // mask to go by its opacity.
  bool makesAlpha(const Xml &node) const {
    const Xml filter = _source.byId(idIn(attribute(node, "filter")));
    if (!isNamed(filter, {"filter"}))
      return false;
    const Xml matrix = filter.first_child();
    // One of which nothing is said, as in a file that was made shorter.
    if (!matrix)
      return true;
    const std::vector<float> n = numbers(attribute(matrix, "values"));
    return isNamed(matrix, {"feColorMatrix"}) && !matrix.next_sibling() &&
           n.size() == 20 && n[4] == 1.0f && n[9] == 1.0f && n[14] == 1.0f &&
           n[18] == 1.0f;
  }
  bool isAlphaOnly(const Xml &mask) const {
    bool any = false;
    for (const Xml &child : mask.children())
      if (child.type() == pugi::node_element) {
        if (!child.attribute("filter") || !makesAlpha(child))
          return false;
        any = true;
      }
    return any;
  }

  void filter(const Xml &xml, const Style &style, Node &node) {
    const std::string_view text = attribute(xml, "filter");
    if (text.empty() || text == "none" || makesAlpha(xml))
      return;
    const Xml named = _source.byId(idIn(text));
    const auto sigma =
        isNamed(named, {"filter"}) ? blurOf(named) : std::nullopt;
    if (!sigma) {
      _leftOut.insert("filters");
      return;
    }
    const auto box = node.bounds(kIdentity);
    if (!box || !(sigma->x() > 0.0f || sigma->y() > 0.0f))
      return;
    const PhVectorTransform toBox = transformOf(*box);
    node.blur = *sigma;
    if (attribute(named, "primitiveUnits") == "objectBoundingBox")
      node.blur = {node.blur.x() * toBox[0], node.blur.y() * toBox[3]};
    _notInPicture.insert("blur");
    auto edges = std::make_shared<Clip>(
        *region(named, attribute(named, "filterUnits") == "userSpaceOnUse",
                style, toBox));
    edges->also = node.clip;
    node.clip = std::move(edges);
  }

  // Of a filter that blurs and does nothing else.
  static std::optional<PhVector2f> blurOf(const Xml &filter) {
    std::optional<PhVector2f> sigma;
    for (const Xml &each : filter.children()) {
      if (each.type() != pugi::node_element)
        continue;
      if (isNamed(each, {"feGaussianBlur"}) && !sigma) {
        if (const std::string_view in = attribute(each, "in");
            in == "SourceAlpha" || in.starts_with("Background"))
          return std::nullopt;
        const std::vector<float> n = numbers(attribute(each, "stdDeviation"));
        if (n.empty())
          sigma = PhVector2f(0.0f, 0.0f);
        else
          sigma = PhVector2f(std::max(n.front(), 0.0f),
                             std::max(n.size() > 1 ? n[1] : n[0], 0.0f));
      } else if (sigma ||
                 // As Figma writes one, first upon nothing.
                 !(isNamed(each, {"feFlood"})
                       ? share(attribute(each, "flood-opacity")) == 0.0f
                       : isNamed(each, {"feBlend"}) &&
                             attribute(each, "in") == "SourceGraphic")) {
        return std::nullopt;
      }
    }
    return sigma;
  }

  const PhSvgSource &_source;
  PhSvg::Result &_result;
  PhVector2f _page{0.0f, 0.0f}; // in the units of its view
  std::set<std::string> _leftOut, _notInPicture;
  size_t _elements = 0, _points = 0;
  std::vector<Xml> _open; // what is being read because something names it
  bool _isClip = false;   // it is the shapes of a clip that are read
  std::unordered_map<std::string, std::vector<PhVectorPaint::Stop>> _stops;
  std::unordered_map<size_t, Costly> _clips;
  std::unordered_map<size_t, std::shared_ptr<const Mask>> _masks;
};

} // namespace

PhSvg::Result PhSvg::read(std::string_view text) {
  Result result;
  PhSvgSource source;
  result.error = source.read(text);
  if (result.error.empty())
    Reader(source, result).run();
  return result;
}
