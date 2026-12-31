#include "scene/composite/PhShapeLayers.hpp"

#include "core/PhOutlines.hpp"
#include "math/PhSpline.hpp"
#include "render/PhVectorShape2d.hpp"
#include "resource/font/PhFontResource.hpp"
#include "resource/vector/PhSvgResource.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/components/PhBlurLayerComponent.hpp"
#include "scene/composite/components/PhGroupLayerComponent.hpp"
#include "scene/composite/components/PhRendererLayerComponent.hpp"
#include "scene/composite/components/PhShapeLayerComponent.hpp"
#include "scene/composite/components/PhShapeModifierLayerComponents.hpp"
#include "scene/composite/components/PhShapePartLayerComponents.hpp"
#include "scene/composite/components/PhSvgLayerComponent.hpp"
#include "scene/composite/components/PhTextLayerComponent.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <numeric>
#include <utility>

namespace {

using namespace PhVectorTransforms;
using PhOutlines::Outline;
using Bounds = PhVectorPath::Bounds;
using Clip = PhVectorDocument::Clip;
using Fill = PhShapeLayerComponent::Fill;
using Kind = PhShapeLayerComponent::Kind;
using Layers = std::vector<std::unique_ptr<PhLayer>>;
using Matte = PhGroupLayerComponent::MatteMode;
using Node = PhVectorDocument::Node;
using Paint = PhVectorDocument::Paint;

// How far a curve may be off where outlines are compared, in pixels.
constexpr float kTolerance = 0.05f;
// Past so many nodes a drawing is made to take forever (masks of masks).
constexpr int kMostNodes = 200'000;
// Outlines of one path that are looked at for what lies in what.
constexpr size_t kMostContours = 3000;

template <typename Component> Component *add(PhLayer &layer) {
  auto made = std::make_shared<Component>();
  auto *raw = made.get();
  layer.addComponent(std::move(made));
  return raw;
}

// Of each of the two numbers.
template <typename Of>
PhVector2f each(const PhVector2f &a, const PhVector2f &b, Of of) {
  return {of(a.x(), b.x()), of(a.y(), b.y())};
}
PhVector2f least(const PhVector2f &a, const PhVector2f &b) {
  return each(a, b,
              [](float one, float other) { return std::min(one, other); });
}
PhVector2f most(const PhVector2f &a, const PhVector2f &b) {
  return each(a, b,
              [](float one, float other) { return std::max(one, other); });
}
PhVector2f parts(const PhVector2f &a, const PhVector2f &of) {
  return each(a, of, [](float one, float other) { return one / other; });
}
PhVector2f sizes(const PhVector2f &a) {
  return {std::abs(a.x()), std::abs(a.y())};
}
float least(const PhVector2f &a) { return std::min(a.x(), a.y()); }
float most(const PhVector2f &a) { return std::max(a.x(), a.y()); }
bool isNumber(const PhVector2f &a) {
  return std::isfinite(a.x()) && std::isfinite(a.y());
}

void grow(Bounds &bounds, float by) {
  bounds.least = bounds.least - PhVector2f(by, by);
  bounds.most = bounds.most + PhVector2f(by, by);
}
void include(std::optional<Bounds> &all, const Bounds &more) {
  if (!all) {
    all = more;
    return;
  }
  all->least = least(all->least, more.least);
  all->most = most(all->most, more.most);
}

double areaOf(std::span<const Outline> outlines) {
  double sum = 0.0;
  for (const Outline &outline : outlines)
    for (size_t i = 0; i < outline.size(); ++i) {
      const PhVector2f &a = outline[i];
      const PhVector2f &b = outline[(i + 1) % outline.size()];
      sum += (double(a.x()) * b.y() - double(b.x()) * a.y()) * 0.5;
    }
  return sum;
}

// ── One outline of a path ────────────────────────────────────────────────────

struct Contour {
  std::vector<PhSplineKnot2f> knots;
  bool closed = false;

  bool isCurved() const {
    return std::ranges::any_of(knots, [](const PhSplineKnot2f &knot) {
      return knot.inTangent.squaredNorm() > 0.0f ||
             knot.outTangent.squaredNorm() > 0.0f;
    });
  }
  bool hasInside() const {
    return knots.size() > 2 || (knots.size() > 1 && isCurved());
  }
  PhVectorPath path(bool closing) const {
    PhVectorPath made;
    made.moveTo(knots.front().position);
    const size_t count = knots.size() - (closing ? 0 : 1);
    for (size_t i = 0; i < count; ++i) {
      const PhSplineKnot2f &a = knots[i], &b = knots[(i + 1) % knots.size()];
      if (a.outTangent.squaredNorm() > 0.0f || b.inTangent.squaredNorm() > 0.0f)
        made.cubicTo(a.position + a.outTangent, b.position + b.inTangent,
                     b.position);
      else
        made.lineTo(b.position);
    }
    if (closing)
      made.close();
    return made;
  }
  Bounds bounds() const {
    return path(closed).bounds(kIdentity).value_or(
        Bounds{knots.front().position, knots.front().position});
  }
};

// The outlines of `path` in the places `m` takes it to.
std::vector<Contour> contoursOf(const PhVectorPath &path,
                                const PhVectorTransform &m) {
  using Step = PhVectorPath::Step;
  std::vector<Contour> all;
  Contour now;
  PhVector2f start{0.0f, 0.0f};
  const auto end = [&](bool closed) {
    auto &knots = now.knots;
    now.closed = closed;
    // Back where it began: the same knot.
    if (closed && knots.size() > 1 &&
        (knots.front().position - knots.back().position).norm() < 1e-4f) {
      knots.front().inTangent = knots.back().inTangent;
      knots.pop_back();
    }
    const bool areNumbers = std::ranges::all_of(knots, [](const auto &knot) {
      return isNumber(knot.position) && isNumber(knot.inTangent) &&
             isNumber(knot.outTangent);
    });
    // One that only goes somewhere draws nothing.
    if (areNumbers && (knots.size() > 1 || (closed && !knots.empty())))
      all.push_back(std::move(now));
    now = {};
  };
  size_t next = 0;
  for (const Step step : path.steps) {
    const size_t takes = step == Step::Cubic ? 3 : step == Step::Close ? 0 : 1;
    if (next + takes > path.points.size())
      break;
    std::array<PhVector2f, 3> p;
    for (size_t i = 0; i < takes; ++i)
      p[i] = moved(m, path.points[next + i]);
    next += takes;
    if (step == Step::Close) {
      if (!now.knots.empty())
        end(true);
      continue;
    }
    if (step == Step::Move) {
      end(false);
      start = p[0];
      now.knots.emplace_back(start);
      continue;
    }
    if (now.knots.empty())
      now.knots.emplace_back(start);
    if (step == Step::Line) {
      now.knots.emplace_back(p[0]);
      continue;
    }
    now.knots.back().outTangent = p[0] - now.knots.back().position;
    now.knots.emplace_back(p[2]);
    now.knots.back().inTangent = p[1] - p[2];
  }
  end(false);
  return all;
}

std::vector<Outline> outlineOf(const Contour &contour) {
  std::vector<Outline> rings;
  for (auto &line : contour.path(true).lines(kIdentity, kTolerance))
    rings.push_back(std::move(line.points));
  return rings;
}

// ── What is inside of several outlines ───────────────────────────────────────

struct Island {
  Contour outline;
  std::vector<Contour> holes;
  size_t from = 0; // which of the outlines it is
  std::vector<size_t> holesFrom;
};
struct Insides {
  std::vector<Island> islands;
  // Its outlines are those of the path, each once. Else they are lines around
  // what those enclose, and a line along the path is something else.
  bool isWhole = true;
  bool isExact = true;
};

// A place well inside of outlines as enclosed() gives them: others may touch
// their corners.
PhVector2f placeIn(std::span<const Outline> outlines) {
  const auto made = PhOutlines::triangles(outlines, false);
  PhVector2f place{0.0f, 0.0f};
  float largest = 0.0f;
  for (size_t i = 0; i + 2 < made.indices.size(); i += 3) {
    const PhVector2f &a = made.points[made.indices[i]];
    const PhVector2f &b = made.points[made.indices[i + 1]];
    const PhVector2f &c = made.points[made.indices[i + 2]];
    if (const float area = PhVector2f(b - a).cross2D(c - a); area > largest) {
      largest = area;
      place = (a + b + c) / 3.0f;
    }
  }
  return place;
}

// Outlines that do not cross, by which of them lies in which.
Insides nested(const std::vector<Contour> &contours,
               const std::vector<std::vector<Outline>> &rings,
               PhOutlines::Rule rule) {
  const size_t count = contours.size();
  std::vector<double> areas(count);
  std::vector<PhVector2f> spots(count);
  std::vector<PhOutlines::Inside> insides;
  insides.reserve(count);
  for (size_t i = 0; i < count; ++i) {
    const auto enclosed = PhOutlines::enclosed(rings[i]);
    areas[i] = std::copysign(areaOf(enclosed), areaOf(rings[i]));
    spots[i] = placeIn(enclosed);
    insides.emplace_back(enclosed);
  }
  std::vector<size_t> order(count);
  std::iota(order.begin(), order.end(), size_t{0});
  std::ranges::stable_sort(order, std::greater{},
                           [&](size_t i) { return std::abs(areas[i]); });

  constexpr size_t kNone = std::numeric_limits<size_t>::max();
  struct Place {
    int turns = 0; // of the outlines around what is just inside of it
    bool filled = false;
    size_t island = kNone; // that it is in, or makes
  };
  std::vector<Place> places(count);
  Insides made;
  std::vector<size_t> islandOf(count, kNone);
  for (size_t at = 0; at < count; ++at) {
    const size_t i = order[at];
    if (areas[i] == 0.0) {
      made.isWhole = false;
      continue;
    }
    // Those before are larger, and the last of them it is in the smallest.
    const PhVector2f &one = spots[i];
    Place around;
    for (size_t before = at; before-- > 0;)
      if (const size_t j = order[before];
          areas[j] != 0.0 && insides[j].contains(one)) {
        around = places[j];
        break;
      }
    Place &place = places[i];
    place = around;
    place.turns += rule == PhOutlines::Rule::EvenOdd || areas[i] > 0.0 ? 1 : -1;
    place.filled = rule == PhOutlines::Rule::EvenOdd ? place.turns % 2 != 0
                                                     : place.turns != 0;
    if (place.filled == around.filled) {
      made.isWhole = false; // nothing changes at it
    } else if (place.filled) {
      place.island = i;
      islandOf[i] = made.islands.size();
      made.islands.push_back({contours[i], {}, i, {}});
    } else if (around.island != kNone) {
      Island &island = made.islands[islandOf[around.island]];
      island.holes.push_back(contours[i]);
      island.holesFrom.push_back(i);
    }
  }
  std::ranges::sort(made.islands, {}, &Island::from);
  return made;
}

Insides insidesOf(const std::vector<Contour> &contours, PhOutlines::Rule rule) {
  if (contours.size() == 1 && rule == PhOutlines::Rule::NonZero)
    return {{{contours.front(), {}, 0, {}}}, true, true};
  std::vector<std::vector<Outline>> rings;
  std::vector<Outline> all;
  for (const Contour &contour : contours) {
    rings.push_back(outlineOf(contour));
    all.insert(all.end(), rings.back().begin(), rings.back().end());
  }
  const auto expected = PhOutlines::enclosed(all, rule);
  if (contours.size() <= kMostContours) {
    Insides made = nested(contours, rings, rule);
    // It is that, unless some of them cross.
    std::vector<Outline> both = expected;
    double area = 0.0;
    const auto take = [&](const Contour &contour, double sign) {
      const auto enclosed = PhOutlines::enclosed(outlineOf(contour));
      area += sign * areaOf(enclosed);
      both.insert(both.end(), enclosed.begin(), enclosed.end());
    };
    for (const Island &island : made.islands) {
      take(island.outline, 1.0);
      for (const Contour &hole : island.holes)
        take(hole, -1.0);
    }
    const double off =
        areaOf(PhOutlines::enclosed(both, PhOutlines::Rule::EvenOdd));
    const double whole = areaOf(expected), least = 1e-4 * whole + 1e-3;
    if (off <= least && std::abs(area - whole) <= least)
      return made;
  }
  std::vector<Contour> lines;
  rings.clear();
  for (const Outline &outline : expected) {
    Contour &contour = lines.emplace_back();
    contour.closed = true;
    for (const PhVector2f &point : outline)
      contour.knots.emplace_back(point);
    rings.push_back({outline});
  }
  Insides made = nested(lines, rings, PhOutlines::Rule::EvenOdd);
  made.isWhole = made.isExact = false;
  return made;
}

// ── The layers ───────────────────────────────────────────────────────────────

// How a pen is stretched: turned, and scaled along its axes, neither larger nor
// smaller as a whole.
struct Frame {
  float degrees = 0.0f;
  PhVector2f scale{1.0f, 1.0f};
  PhVectorTransform places() const {
    return placing({0.0f, 0.0f}, {0.0f, 0.0f}, degrees, scale);
  }
};

Frame frameOf(const PhVectorTransform &m) {
  if (keepsCircles(m))
    return {};
  const Ellipse drawn = ellipseOf(m);
  const float mean = scaleOf(m);
  return {std::atan2(drawn.axis.y(), drawn.axis.x()) * 180.0f /
              std::numbers::pi_v<float>,
          drawn.radii / mean};
}

// Where the page lies in the layer, from its pivot on.
Bounds pageOf(const PhShapeLayers::How &how) {
  const PhVector2f least(-how.pivot.cwiseProduct(how.size));
  return {least, least + how.size};
}

class Maker {
public:
  explicit Maker(const PhShapeLayers::How &how) : _how(how) {}

  PhShapeLayers::Made made;

  Layers node(const Node &node, const PhVectorTransform &around) {
    if (--_left < 0)
      made.isTooMuch = true;
    if (made.isTooMuch || !(node.opacity > 0.0f))
      return {};
    const PhVectorTransform m = joined(node.transform, around);
    const float scale = scaleOf(m);
    if (!(scale > 0.0f) || !std::isfinite(scale))
      return {};
    // Nothing is left of what is in no part of it.
    if (node.clip && node.clip->parts.empty())
      return {};

    Layers content;
    for (const Node &child : node.children)
      std::ranges::move(this->node(child, m), std::back_inserter(content));
    if (!node.path.steps.empty())
      std::ranges::move(leaf(node, m), std::back_inserter(content));
    if (content.empty())
      return {};

    const float opacity = std::min(node.opacity, 1.0f);
    const float sigma = node.blur.x() > 0.0f || node.blur.y() > 0.0f
                            ? 0.5f *
                                  (std::max(node.blur.x(), 0.0f) +
                                   std::max(node.blur.y(), 0.0f)) *
                                  scale
                            : 0.0f;
    if (sigma > 0.0f && (node.blur.x() != node.blur.y() || !keepsCircles(m)))
      note("A blur that is wider one way is as wide in all.");
    const bool isCut = node.clip || node.mask;
    if (content.size() == 1 && !isCut && canTake(*content.front(), sigma)) {
      PhLayer &only = *content.front();
      if (!node.name.empty())
        only.setName(node.name);
      if (opacity < 1.0f) {
        only.setOpacity(only.opacity() * opacity);
        if (paintsOf(only) > 1)
          group(only);
      }
      if (sigma > 0.0f)
        add<PhBlurLayerComponent>(only)->setRadius(sigma * 2.0f);
      return content;
    }
    if (!isCut && !(sigma > 0.0f) && opacity >= 1.0f && node.name.empty())
      return content;

    const std::string name = node.name.empty() ? "Group" : node.name;
    if (!isCut || !(node.mask && node.clip)) {
      auto made = wrap(std::move(content), name);
      finish(*made, sigma, opacity);
      if (node.clip)
        cut(*made, clip(*node.clip, m), Matte::Alpha);
      else if (node.mask)
        cut(*made, mask(*node.mask, m),
            node.mask->byOpacity ? Matte::Alpha : Matte::Luma);
      return one(std::move(made));
    }
    // A group has one matte.
    auto inner = wrap(std::move(content), "Clipped");
    finish(*inner, sigma, 1.0f);
    cut(*inner, clip(*node.clip, m), Matte::Alpha);
    auto outer = wrap(one(std::move(inner)), name);
    finish(*outer, 0.0f, opacity);
    cut(*outer, mask(*node.mask, m),
        node.mask->byOpacity ? Matte::Alpha : Matte::Luma);
    return one(std::move(outer));
  }

  // All of it, as see-through as its colours are: what lies under something
  // else in it is not seen through that.
  Layers whole(const Node &root, const PhVectorTransform &around) {
    Layers all = node(root, around);
    const float opacity = std::clamp(
        _how.tint.a * (_how.oneColor ? _how.oneColor->a : 1.0f), 0.0f, 1.0f);
    if (all.empty() || opacity >= 1.0f)
      return all;
    if (all.size() > 1)
      all = one(wrap(std::move(all), "Group"));
    PhLayer &only = *all.front();
    only.setOpacity(only.opacity() * opacity);
    if (paintsOf(only) > 1)
      group(only);
    return all;
  }

  // All of the page.
  std::unique_ptr<PhLayer> page() {
    PhVectorDocument::Paint white;
    white.color = PhColor::White;
    Contour whole;
    whole.closed = true;
    const Bounds page = pageOf(_how);
    for (const PhVector2f &corner :
         {page.least, PhVector2f(page.most.x(), page.least.y()), page.most,
          PhVector2f(page.least.x(), page.most.y())})
      whole.knots.emplace_back(corner);
    auto layer = shape(whole, {}, "Page");
    paintFill(*layer, white, kIdentity);
    return layer;
  }

private:
  static Layers one(std::unique_ptr<PhLayer> layer) {
    Layers all;
    all.push_back(std::move(layer));
    return all;
  }
  void note(const std::string &what) {
    if (std::ranges::find(made.notes, what) == made.notes.end())
      made.notes.push_back(what);
  }
  std::unique_ptr<PhLayer> layer(const std::string &name) {
    if (++_layers > PhShapeLayers::kMostLayers)
      made.isTooMuch = true;
    return std::make_unique<PhLayer>(name);
  }

  // ── Groups ─────────────────────────────────────────────────────────────

  static PhGroupLayerComponent *group(PhLayer &layer) {
    if (auto *there = layer.getComponent<PhGroupLayerComponent>())
      return there;
    return add<PhGroupLayerComponent>(layer);
  }
  // How many lie over one another in it.
  static size_t paintsOf(const PhLayer &layer) {
    size_t count = 0;
    if (const auto *shape = layer.getComponent<PhShapeLayerComponent>())
      count += (shape->fill() != Fill::None) + (shape->lineWidth() > 0.0f) +
               layer.getComponents<PhShapePartLayerComponent>().size();
    if (!layer.getComponent<PhShapeMergeLayerComponent>())
      count += layer.childCount();
    return count;
  }
  // Whether it can be blurred and faded itself, and not in a group.
  static bool canTake(const PhLayer &layer, float sigma) {
    if (!(sigma > 0.0f))
      return true;
    const auto *how = layer.getComponent<PhGroupLayerComponent>();
    return !(how && how->matteLayer()) &&
           !layer.getComponent<PhBlurLayerComponent>() &&
           layer.scale() == PhVector2f(1.0f, 1.0f);
  }
  static void finish(PhLayer &layer, float sigma, float opacity) {
    if (sigma > 0.0f)
      add<PhBlurLayerComponent>(layer)->setRadius(sigma * 2.0f);
    if (opacity < 1.0f) {
      layer.setOpacity(opacity);
      group(layer);
    }
  }
  // What it is in, in the places of what it lies in.
  static Bounds boundsOf(const PhLayer &layer) {
    const PhVectorTransform to = placing({0.0f, 0.0f}, layer.position(),
                                         layer.rotation(), layer.scale());
    const PhVector2f half(layer.size() * 0.5f);
    std::optional<Bounds> all;
    for (const float x : {-half.x(), half.x()})
      for (const float y : {-half.y(), half.y()}) {
        const PhVector2f at = moved(to, {x, y});
        include(all, {at, at});
      }
    return *all;
  }
  std::unique_ptr<PhLayer> wrap(Layers content, const std::string &name) {
    std::optional<Bounds> all;
    for (const auto &each : content)
      include(all, boundsOf(*each));
    auto made = layer(name);
    if (!all)
      return made;
    const PhVector2f middle((all->least + all->most) * 0.5f);
    made->setPosition(middle);
    made->setSize(most(all->most - all->least, {1.0f, 1.0f}));
    for (auto &each : content) {
      each->setPosition(each->position() - middle);
      made->addChild(std::move(each));
    }
    return made;
  }
  // By what lies in the places the layer does.
  static void cut(PhLayer &layer, std::unique_ptr<PhLayer> by, Matte mode) {
    by->setPosition(by->position() - layer.position());
    PhLayer *matte = layer.addChild(std::move(by));
    auto *how = group(layer);
    how->setMatte(PhRef<PhLayer>(matte));
    how->setMatteMode(mode);
  }

  std::unique_ptr<PhLayer> clip(const Clip &clip, const PhVectorTransform &m) {
    const bool before = std::exchange(_isMatte, true);
    if (--_left < 0)
      made.isTooMuch = true;
    Layers parts;
    for (const Clip::Part &part : clip.parts) {
      if (made.isTooMuch)
        break;
      Node node;
      node.path = part.path;
      node.transform = part.transform;
      node.rule = part.rule;
      node.clip = part.clip;
      node.fill.emplace().color = PhColor::White;
      std::ranges::move(this->node(node, m), std::back_inserter(parts));
    }
    std::unique_ptr<PhLayer> all;
    if (parts.size() == 1 && !clip.also)
      all = std::move(parts.front());
    else
      all = wrap(std::move(parts), "Clip");
    all->setName("Clip");
    if (clip.also && !made.isTooMuch)
      cut(*all, this->clip(*clip.also, m), Matte::Alpha);
    _isMatte = before;
    return all;
  }
  std::unique_ptr<PhLayer> mask(const PhVectorDocument::Mask &mask,
                                const PhVectorTransform &m) {
    const bool before = std::exchange(_isMatte, true);
    Layers content = node(*mask.content, m);
    _isMatte = before;
    auto all = content.size() == 1 ? std::move(content.front())
                                   : wrap(std::move(content), "Mask");
    all->setName("Mask");
    return all;
  }

  // ── Shapes ─────────────────────────────────────────────────────────────

  PhColor colorOf(PhColor color) const {
    if (_isMatte)
      return color;
    if (_how.oneColor) {
      const PhColor &one = *_how.oneColor;
      color = {one.r, one.g, one.b, color.a};
    }
    const PhColor &tint = _how.tint;
    return {color.r * tint.r, color.g * tint.g, color.b * tint.b, color.a};
  }

  // What a paint is where a layer is, in what the shape takes.
  struct Look {
    Fill fill = Fill::Solid;
    PhColor color;
    PhGradient gradient;
    PhVector2f start, end, focus{0.0f, 0.0f};
    float aspect = 1.0f;
    PhVectorPaint::Spread spread = PhVectorPaint::Spread::Pad;
    float offset = 0.0f;

    template <typename On> void putOn(On &on) const {
      on.setGradientStart(start);
      on.setGradientEnd(end);
      on.setGradientFocus(focus);
      on.setGradientAspect(aspect);
      on.setGradientSpread(spread);
      on.setGradientOffset(offset);
    }
  };
  // `t`: from the places of the paint to pixels of the layer, from its middle.
  Look lookOf(const Paint &paint, const PhVectorTransform &t,
              const PhVector2f &size) {
    Look look;
    look.color = colorOf(paint.color);
    if (paint.kind == PhVectorPaint::Kind::Solid)
      return look;
    const auto back = inverted(t);
    if (paint.stops.empty() || !back)
      return look;
    const PhVectorTransform to = joined(*back, paint.toGradient);
    const auto fromGradient = inverted(to);
    const bool isLinear = paint.kind == PhVectorPaint::Kind::Linear;
    const PhVector2f along(to[0], to[2]);
    if (isLinear ? !(along.squaredNorm() > 0.0f) : !fromGradient) {
      look.color = colorOf(paint.stops.back().color);
      return look;
    }
    const bool isAngular = paint.kind == PhVectorPaint::Kind::Angular;
    look.fill = isLinear    ? Fill::Linear
                : isAngular ? Fill::Angular
                            : Fill::Radial;
    look.spread = paint.spread;
    PhVector2f start, way; // from 0 to 1, in pixels
    float inner = 0.0f;
    bool goesBack = false; // from its last colour to its first
    if (isLinear) {
      way = along / along.squaredNorm();
      start = way * -to[4]; // across the middle of the layer
    } else if (isAngular) {
      const PhVectorTransform &m = *fromGradient;
      start = {m[4], m[5]};
      way = {m[0], m[1]};
      // Of a shape it goes round to the right of the way.
      const float square = way.squaredNorm();
      const float right = (m[2] * way.y() - m[3] * way.x()) / square;
      goesBack = right < 0.0f;
      look.aspect = std::abs(right);
      if (std::abs(m[2] * way.x() + m[3] * way.y()) > 0.01f * square)
        note("An angular gradient that is slanted is upright now.");
    } else {
      const PhVectorTransform &m = *fromGradient;
      start = {m[4], m[5]};
      const auto [axis, radii] = ellipseOf(m);
      way = axis * radii.x();
      look.aspect = radii.y() / radii.x();
      // What starts from a circle and not from a place is as what starts
      // further back, as far as the first colour is held.
      inner = paint.focalRadiusWithin();
      if (inner > 0.0f && look.spread != PhVectorPaint::Spread::Pad)
        note("A gradient that repeats itself does so from its middle on.");
      const PhVector2f from(paint.focalWithin() / (1.0f - inner));
      const PhVector2f off(m[0] * from.x() + m[2] * from.y(),
                           m[1] * from.x() + m[3] * from.y());
      look.focus = {off.dot(axis) / radii.x(),
                    off.dot(PhVector2f(-axis.y(), axis.x())) / radii.y()};
    }
    std::vector<PhGradientStop> stops;
    for (const PhVectorPaint::Stop &stop : paint.stops)
      stops.push_back({inner + (1.0f - inner) * std::clamp(stop.at, 0.0f, 1.0f),
                       colorOf(stop.color)});
    if (goesBack) {
      std::ranges::reverse(stops);
      for (PhGradientStop &stop : stops)
        stop.position = 1.0f - stop.position;
    }
    look.offset = paint.offset * (goesBack ? -1.0f : 1.0f - inner);
    look.gradient.setStops(std::move(stops));
    look.start = parts(start, size) + PhVector2f(0.5f, 0.5f);
    look.end = parts(start + way, size) + PhVector2f(0.5f, 0.5f);
    return look;
  }

  // `places`: from those of the paint to those the shape was made in.
  void paintFill(PhLayer &layer, const Paint &paint,
                 const PhVectorTransform &places) {
    const Look look = lookOf(paint, joined(places, _toMiddle), layer.size());
    auto *shape = layer.getComponent<PhShapeLayerComponent>();
    shape->setFill(look.fill);
    shape->setFillColor(look.color);
    if (look.fill == Fill::Solid)
      return;
    shape->setFillGradient(look.gradient);
    look.putOn(*shape);
  }

  template <typename Line>
  void drawLine(Line &line, const PhVectorPen &pen, float scale) {
    using Cap = PhShapeLayerComponent::Cap;
    using End = PhOutlines::Pen::Cap;
    line.setLineWidth(pen.width * scale);
    line.setLineCap(pen.cap == End::Round    ? Cap::Round
                    : pen.cap == End::Square ? Cap::Square
                                             : Cap::Flat);
    line.setLineJoin(pen.join);
    line.setMiterLimit(pen.miterLimit);
    const auto &dashes = pen.dashes;
    if (dashes.empty())
      return;
    const float dash = dashes[0], gap = dashes[dashes.size() > 1 ? 1 : 0];
    for (size_t i = 0; i < dashes.size() * 2; ++i)
      if (dashes[i % dashes.size()] != (i % 2 ? gap : dash)) {
        note(
            "Of a line with several lengths of dashes only the first is kept.");
        break;
      }
    if (!(gap > 0.0f))
      return;
    // One of no length is a dot, where its ends are drawn.
    line.setDash(std::max(dash * scale, 1e-3f));
    line.setGap(gap * scale);
    line.setDashOffset(pen.dashOffset * scale);
  }
  void paintLine(PhLayer &layer, const Node &node,
                 const PhVectorTransform &places) {
    const float scale = scaleOf(places);
    const Look look =
        lookOf(*node.stroke, joined(places, _toMiddle), layer.size());
    if (look.fill == Fill::Solid) {
      auto *shape = layer.getComponent<PhShapeLayerComponent>();
      drawLine(*shape, node.pen, scale);
      shape->setLineColor(look.color);
      return;
    }
    auto *line = add<PhShapeLineLayerComponent>(layer);
    drawLine(*line, node.pen, scale);
    line->setPaint(look.fill);
    line->setLineGradient(look.gradient);
    look.putOn(*line);
  }

  // A layer around the outline, with neither a fill nor a line yet.
  std::unique_ptr<PhLayer> shape(const Contour &contour, const Frame &frame,
                                 const std::string &name,
                                 bool isDashed = false) {
    const Bounds bounds = contour.bounds();
    const PhVector2f middle((bounds.least + bounds.most) * 0.5f);
    // A straight line has a layer too.
    const PhVector2f size(most(bounds.most - bounds.least, {1.0f, 1.0f}));
    const PhVector2f corner(middle - size * 0.5f);
    _toMiddle = {1.0f, 0.0f, 0.0f, 1.0f, -middle.x(), -middle.y()};

    // Dashes begin where the outline does.
    const Kind kind = isDashed ? Kind::Path : kindOf(contour, bounds);
    auto made = layer(!name.empty()             ? name
                      : kind == Kind::Rectangle ? "Rectangle"
                      : kind == Kind::Ellipse   ? "Ellipse"
                                                : "Path");
    made->setSize(size);
    made->setPosition(moved(frame.places(), middle));
    made->setRotation(frame.degrees);
    made->setScale(frame.scale);
    add<PhRendererLayerComponent>(*made);
    auto *shape = add<PhShapeLayerComponent>(*made);
    if (kind == Kind::Path) {
      PhSpline2f outline;
      outline.setClosed(contour.closed);
      outline.setInterpolation(contour.isCurved()
                                   ? PhSplineInterpolation::Bezier
                                   : PhSplineInterpolation::Linear);
      auto knots = contour.knots;
      for (PhSplineKnot2f &knot : knots) {
        knot.position = parts(knot.position - corner, size);
        knot.inTangent = parts(knot.inTangent, size);
        knot.outTangent = parts(knot.outTangent, size);
      }
      while (knots.size() < 2)
        knots.push_back(knots.back());
      outline.setKnots(std::move(knots));
      // One around something has three points at least.
      while (contour.closed && outline.knotCount() < 3)
        outline.splitSegment(0, 0.5f);
      PhVectorShape2d drawn;
      drawn.setOutline(std::move(outline));
      shape->setVectorShape(std::move(drawn));
    }
    shape->setKind(kind);
    shape->setFill(Fill::None);
    shape->setLineWidth(0.0f);
    return made;
  }

  // A plain one where it is that.
  static Kind kindOf(const Contour &contour, const Bounds &bounds) {
    const PhVector2f size(bounds.most - bounds.least);
    if (!contour.closed || contour.knots.size() != 4 || !(least(size) >= 1.0f))
      return Kind::Path;
    const float slack = 1e-3f * most(size);
    const PhVector2f middle((bounds.least + bounds.most) * 0.5f);
    const auto isAt = [&](const PhVector2f &a, const PhVector2f &b) {
      return (a - b).norm() <= slack;
    };
    if (!contour.isCurved()) {
      // Its corners one after the other, whichever way and wherever it begins.
      for (size_t i = 0; i < 4; ++i) {
        const PhVector2f &a = contour.knots[i].position;
        const PhVector2f &b = contour.knots[(i + 1) % 4].position;
        const PhVector2f &c = contour.knots[(i + 2) % 4].position;
        const PhVector2f off(sizes(a - middle) - size * 0.5f);
        const PhVector2f side(sizes(b - a));
        if (most(sizes(off)) > slack || least(side) > slack ||
            !isAt(c, PhVector2f(middle * 2.0f - a)))
          return Kind::Path;
      }
      return Kind::Rectangle;
    }
    constexpr float kRound = 0.5522847498f; // a quarter of a circle
    for (size_t i = 0; i < 4; ++i) {
      const PhSplineKnot2f &knot = contour.knots[i];
      const PhSplineKnot2f &next = contour.knots[(i + 1) % 4];
      const PhVector2f from(knot.position - middle), to(next.position - middle);
      const PhVector2f away(sizes(from));
      if (!(isAt(away, {size.x() * 0.5f, 0.0f}) ||
            isAt(away, {0.0f, size.y() * 0.5f})) ||
          std::abs(from.dot(to)) > slack * most(size) ||
          !isAt(knot.outTangent, PhVector2f(to * kRound)) ||
          !isAt(next.inTangent, PhVector2f(from * kRound)))
        return Kind::Path;
    }
    return Kind::Ellipse;
  }

  // One with its holes, in the places the contours are in.
  std::unique_ptr<PhLayer> island(const Island &island, const Frame &frame,
                                  bool isDashed) {
    Layers holes;
    for (const Contour &hole : island.holes) {
      holes.push_back(shape(hole, {}, "Hole"));
      holes.back()->getComponent<PhShapeLayerComponent>()->setFill(Fill::Solid);
    }
    auto made = shape(island.outline, frame, "", isDashed);
    if (holes.empty())
      return made;
    const PhVector2f middle(-_toMiddle[4], -_toMiddle[5]);
    for (auto &hole : holes) {
      hole->setPosition(hole->position() - middle);
      made->addChild(std::move(hole));
    }
    add<PhShapeMergeLayerComponent>(*made)->setOperation(
        PhShapeMergeLayerComponent::Operation::Subtract);
    return made;
  }

  static bool isSeen(const std::optional<Paint> &paint) {
    return paint &&
           (paint->kind == PhVectorPaint::Kind::Solid ||
            !paint->stops.empty()) &&
           paint->mostOpacity() > 0.0f;
  }
  // Whether no line of one of them comes near another.
  static bool areApart(const std::vector<Island> &islands, float width) {
    if (islands.size() > 500)
      return false;
    std::vector<Bounds> all;
    for (const Island &island : islands) {
      Bounds own = island.outline.bounds();
      grow(own, width);
      for (const Bounds &other : all)
        if (most(own.least - other.most) < 0.0f &&
            most(other.least - own.most) < 0.0f)
          return false;
      all.push_back(own);
    }
    return true;
  }

  Layers leaf(const Node &node, const PhVectorTransform &m) {
    const bool isFilled = isSeen(node.fill);
    const bool isDrawn = isSeen(node.stroke) && node.pen.width > 0.0f;
    // A pen that is stretched has a layer that is stretched so.
    const Frame frame = isDrawn ? frameOf(m) : Frame{};
    const auto back = inverted(frame.places());
    const PhVectorTransform inside = back ? joined(m, *back) : m;
    bool isOne = isFilled && isDrawn;

    Layers all;
    if (isFilled) {
      std::vector<Contour> contours, closed;
      contours = contoursOf(node.path, inside);
      for (const Contour &contour : contours)
        if (contour.hasInside()) {
          closed.push_back(contour);
          closed.back().closed = true;
        }
      const Insides insides = insidesOf(closed, node.rule);
      if (!insides.isExact && std::ranges::any_of(closed, &Contour::isCurved))
        note("Curves that cross one another are many short lines now.");
      // The line around what is filled, where that is the same.
      isOne = isOne && insides.isWhole && closed.size() == contours.size() &&
              std::ranges::all_of(contours, &Contour::closed) &&
              (node.pen.dashes.empty() || closed.size() == 1) &&
              (insides.islands.size() < 2 ||
               areApart(insides.islands, node.pen.width * scaleOf(inside)));
      for (const Island &each : insides.islands) {
        if (made.isTooMuch)
          return {};
        auto layer = island(each, frame, isOne && !node.pen.dashes.empty());
        paintFill(*layer, *node.fill, inside);
        if (isOne)
          paintLine(*layer, node, inside);
        all.push_back(std::move(layer));
      }
    }
    if (isDrawn && !isOne) {
      const std::vector<Contour> contours = contoursOf(node.path, inside);
      // Where faint ones cross they are no darker, as one line.
      Node line;
      line.stroke = node.stroke;
      line.pen = node.pen;
      const float opacity = line.stroke->color.a;
      const bool isFaint = contours.size() > 1 && opacity < 1.0f &&
                           line.stroke->kind == PhVectorPaint::Kind::Solid;
      if (isFaint)
        line.stroke->color.a = 1.0f;
      Layers lines;
      for (const Contour &contour : contours) {
        if (made.isTooMuch)
          return {};
        auto layer = shape(contour, frame, isFilled ? "Line" : "",
                           !node.pen.dashes.empty());
        paintLine(*layer, line, inside);
        lines.push_back(std::move(layer));
      }
      if (isFaint) {
        lines = one(wrap(std::move(lines), "Lines"));
        finish(*lines.front(), 0.0f, opacity);
      }
      std::ranges::move(lines, std::back_inserter(all));
    }
    if (all.size() < 2)
      return all;
    return one(wrap(std::move(all), node.name.empty() ? "Path" : node.name));
  }

  const PhShapeLayers::How &_how;
  int _left = kMostNodes;
  size_t _layers = 0;
  bool _isMatte = false; // keeps its own colours
  // From where the last shape was made to the middle of its layer.
  PhVectorTransform _toMiddle = kIdentity;
};

// How far what is seen of it reaches, in the places `around` takes it to.
std::optional<Bounds> reachOf(const Node &node, const PhVectorTransform &around,
                              int &left) {
  if (--left < 0 || !(node.opacity > 0.0f))
    return std::nullopt;
  const PhVectorTransform m = joined(node.transform, around);
  std::optional<Bounds> all;
  for (const Node &child : node.children)
    if (const auto more = reachOf(child, m, left))
      include(all, *more);
  const float scale = scaleOf(m);
  if (node.fill || node.stroke)
    if (auto own = node.path.bounds(m)) {
      const float width = node.stroke ? node.pen.width * scale * 0.5f : 0.0f;
      grow(*own, width);
      include(all, *own);
    }
  if (!all)
    return all;
  const float spread = std::max(most(node.blur), 0.0f) * scale * 3.0f;
  grow(*all, spread);
  for (const Clip *clip = node.clip.get(); clip; clip = clip->also.get()) {
    std::optional<Bounds> within;
    for (const Clip::Part &part : clip->parts)
      if (const auto more = part.path.bounds(joined(part.transform, m)))
        include(within, *more);
    if (!within)
      return std::nullopt;
    all->least = most(all->least, within->least);
    all->most = least(all->most, within->most);
  }
  return all;
}

} // namespace

PhShapeLayers::Made PhShapeLayers::make(const PhVectorDocument &document,
                                        const How &how) {
  const PhVector2f &page = document.size, &size = how.size;
  if (!(least(page) > 0.0f) || !(least(size) > 0.0f) || !isNumber(page) ||
      !isNumber(size))
    return {};
  // From the page's upper left corner to the layer's pivot, Y up.
  const Bounds whole = pageOf(how);
  const PhVectorTransform places{
      size.x() / page.x(), 0.0f,          0.0f, -size.y() / page.y(),
      whole.least.x(),     whole.most.y()};
  Maker maker(how);
  Layers layers = maker.whole(document.root, places);
  if (!maker.made.isTooMuch && !layers.empty()) {
    int left = kMostNodes;
    if (const auto reach = reachOf(document.root, places, left)) {
      const PhVector2f past(
          most(whole.least - reach->least, reach->most - whole.most));
      if (most(past) > 0.5f)
        maker.made.page = maker.page();
    }
  }
  if (maker.made.isTooMuch)
    maker.made.page.reset();
  else
    maker.made.layers = std::move(layers);
  return std::move(maker.made);
}

PhLayerComponent *PhShapeLayers::pictureOn(const PhLayer &layer) {
  if (auto *svg = layer.getComponent<PhSvgLayerComponent>())
    return svg;
  return layer.getComponent<PhTextLayerComponent>();
}

PhShapeLayers::Of PhShapeLayers::of(const PhLayer &layer) {
  Of all;
  How how;
  how.size = layer.size();
  how.pivot = layer.pivot();
  if (const auto *renderer = layer.getComponent<PhRendererLayerComponent>())
    how.tint = renderer->tint();
  if (const auto *svg = layer.getComponent<PhSvgLayerComponent>()) {
    const auto drawing = svg->picture() ? svg->picture()->drawing() : nullptr;
    if (!drawing) {
      all.whyNot = "Its SVG is not there, or not read yet.";
      return all;
    }
    if (svg->singleColor())
      how.oneColor = svg->color();
    static_cast<Made &>(all) = make(*drawing->document, how);
  } else if (auto *text = layer.getComponent<PhTextLayerComponent>()) {
    PhVectorDocument document = text->drawing();
    if (document.root.children.empty())
      document = text->drawing(true);
    static_cast<Made &>(all) = make(document, how);
    all.page.reset(); // which cuts no text
  } else {
    all.whyNot = "There is no SVG or text on it.";
    return all;
  }
  if (all.isTooMuch)
    all.whyNot =
        "It would be more than " + std::to_string(kMostLayers) + " layers.";
  else if (all.layers.empty())
    all.whyNot = "It has no shapes.";
  return all;
}

std::optional<std::vector<PhShapeLayers::Island>>
PhShapeLayers::islandsOf(std::span<const PhVectorPath> outlines,
                         PhOutlines::Rule rule) {
  std::vector<Contour> contours;
  for (const PhVectorPath &path : outlines) {
    auto own = contoursOf(path, kIdentity);
    if (own.size() != 1)
      return std::nullopt;
    contours.push_back(std::move(own.front()));
    contours.back().closed = true;
  }
  if (contours.empty())
    return std::nullopt;
  const Insides insides = insidesOf(contours, rule);
  if (!insides.isWhole)
    return std::nullopt;
  std::vector<Island> all;
  for (const auto &each : insides.islands)
    all.push_back({each.from, each.holesFrom});
  return all;
}
