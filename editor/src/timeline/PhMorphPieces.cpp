#include "timeline/PhMorphPieces.hpp"

#include "timeline/PhShapeMotions.hpp"
#include "timeline/PhTimelineOwner.hpp"
#include <core/PhLog.hpp>
#include <core/PhPathEdits.hpp>
#include <math/PhAssignment.hpp>
#include <math/PhMatrix.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneCompositeArchive.hpp>
#include <scene/composite/PhShapeLayers.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhShapeModifierLayerComponents.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace PhMorphPieces {

namespace {

using Merge = PhShapeMergeLayerComponent;
using Modifier = PhShapeModifierLayerComponent;
using Bounds = PhVectorPath::Bounds;
using Costs = std::vector<std::vector<float>>;
namespace Transforms = PhVectorTransforms;

// How far a line in place of a curve may be off, in pixels of the layer.
constexpr float kTolerance = 0.02f;
// More than any two that can become one another.
constexpr float kNever = 1000.0f;

double areaOf(const PhVectorShape2d &shape) {
  const auto points = shape.contour();
  double area = 0.0;
  for (size_t i = 0; i < points.size(); ++i) {
    const PhVector2f &a = points[i], &b = points[(i + 1) % points.size()];
    area +=
        static_cast<double>(a.x()) * b.y() - static_cast<double>(a.y()) * b.x();
  }
  return std::abs(area);
}

bool isModified(const PhLayer &layer) {
  return std::ranges::any_of(
      layer.allComponents(), [](const PhLayerComponent *component) {
        const auto *modifier = dynamic_cast<const Modifier *>(component);
        return modifier && modifier->isEnabled();
      });
}

// Itself with its holes; nothing where it is more than that.
std::optional<Piece> plainOf(PhLayer &layer) {
  Piece made;
  made.layer = &layer;
  made.shape = layer.getEnabledComponent<Shape>();
  const auto holes = holesOf(layer);
  if (!made.shape || !holes || (!holes->empty() && !isClosed(*made.shape)))
    return std::nullopt;
  made.outline = made.shape->asPath();
  if (holes->empty())
    return made;
  const auto back = Transforms::inverted(Placing::of(layer).rect());
  if (!back)
    return std::nullopt;
  for (PhLayer *hole : *holes)
    made.holes.push_back(hole->getEnabledComponent<Shape>()->asPath().moved(
        Transforms::joined(Placing::of(*hole).transform(), *back)));
  made.holeLayers = *holes;
  return made;
}

// What the modifiers of its shape make of it, in pixels.
PhVectorPath madeOf(const PhLayer &layer) {
  const auto pathOf = [](const PhLayer &layer) {
    Shape &shape = *layer.getEnabledComponent<Shape>();
    shape.bringUpToDate();
    return shape.madePath();
  };
  if (layer.isActiveInHierarchy())
    return pathOf(layer);
  // There are no parts to merge where none is shown.
  const auto shown = PhSceneCompositeArchive::instantiateLayer(
      PhSceneCompositeArchive::saveLayer(layer));
  if (!shown || !shown->getEnabledComponent<Shape>())
    return pathOf(layer);
  shown->setActive(true);
  return pathOf(*shown);
}

// ── What they look like ──────────────────────────────────────────────────────

struct Looks {
  Bounds bounds{{0.0f, 0.0f}, {0.0f, 0.0f}};
  PhColor color;
  bool closed = true;

  PhVector2f middle() const {
    return PhVector2f((bounds.least + bounds.most) * 0.5f);
  }
  float size() const {
    return (bounds.most - bounds.least).norm() / std::sqrt(2.0f);
  }
};

PhColor colorOf(const Shape &shape) {
  if (shape.fill() == Shape::Fill::None)
    return shape.lineColor();
  return shape.hasGradient() ? shape.fillGradient().color(0.5f)
                             : shape.fillColor();
}

std::vector<Looks> looksOf(std::span<const Piece> pieces) {
  std::vector<Looks> all;
  for (const Piece &piece : pieces) {
    Looks &looks = all.emplace_back();
    if (const auto bounds = piece.outline.path().bounds(placesOf(*piece.layer)))
      looks.bounds = *bounds;
    looks.color = colorOf(*piece.shape);
    looks.closed = piece.outline.closed();
  }
  return all;
}

// What all of them are in.
struct Whole {
  PhVector2f middle{0.0f, 0.0f};
  float size = 1.0f;
};
Whole wholeOf(std::span<const Looks> all) {
  Bounds bounds = all.front().bounds;
  for (const Looks &each : all) {
    bounds.least = {std::min(bounds.least.x(), each.bounds.least.x()),
                    std::min(bounds.least.y(), each.bounds.least.y())};
    bounds.most = {std::max(bounds.most.x(), each.bounds.most.x()),
                   std::max(bounds.most.y(), each.bounds.most.y())};
  }
  const float size = (bounds.most - bounds.least).maxCoeff();
  return {PhVector2f((bounds.least + bounds.most) * 0.5f),
          size > 1e-6f && std::isfinite(size) ? size : 1.0f};
}

// How unlike each other they are, each in what it is a part of.
Costs costsOf(std::span<const Looks> from, std::span<const Looks> to) {
  const Whole a = wholeOf(from), b = wholeOf(to);
  Costs costs(from.size(), std::vector<float>(to.size()));
  for (size_t i = 0; i < from.size(); ++i)
    for (size_t j = 0; j < to.size(); ++j) {
      const PhVector2f apart((from[i].middle() - a.middle) / a.size -
                             (to[j].middle() - b.middle) / b.size);
      const float larger = from[i].size() / a.size - to[j].size() / b.size;
      const PhColor &x = from[i].color, &y = to[j].color;
      const float red = x.r - y.r, green = x.g - y.g, blue = x.b - y.b;
      const float order = static_cast<float>(i) / from.size() -
                          static_cast<float>(j) / to.size();
      const float cost =
          apart.squaredNorm() + larger * larger +
          0.05f * std::min(red * red + green * green + blue * blue, 3.0f) +
          1e-4f * std::abs(order);
      costs[i][j] = from[i].closed != to[j].closed ? kNever
                    : std::isfinite(cost) ? std::min(cost, kNever * 0.5f)
                                          : kNever * 0.5f;
    }
  return costs;
}

Costs turned(const Costs &costs) {
  Costs made(costs.front().size(), std::vector<float>(costs.size()));
  for (size_t i = 0; i < costs.size(); ++i)
    for (size_t j = 0; j < costs[i].size(); ++j)
      made[j][i] = costs[i][j];
  return made;
}

// For each column its row, every row having one: there are no more of these.
std::vector<size_t> cheapest(const Costs &costs) {
  const size_t columns = costs.front().size();
  std::vector<size_t> rowOf(columns, costs.size());
  const std::vector<int> columnOf = phCheapestAssignment(costs);
  for (size_t i = 0; i < columnOf.size(); ++i)
    rowOf[static_cast<size_t>(columnOf[i])] = i;
  for (size_t j = 0; j < columns; ++j)
    if (rowOf[j] == costs.size()) {
      rowOf[j] = 0;
      for (size_t i = 1; i < costs.size(); ++i)
        if (costs[i][j] < costs[rowOf[j]][j])
          rowOf[j] = i;
    }
  return rowOf;
}

// The same with none before the row of the column before.
std::vector<size_t> cheapestInOrder(const Costs &costs) {
  const size_t rows = costs.size(), columns = costs.front().size();
  constexpr double kNone = std::numeric_limits<double>::infinity();
  std::vector<std::vector<double>> total(rows,
                                         std::vector<double>(columns, kNone));
  total[0][0] = costs[0][0];
  for (size_t j = 1; j < columns; ++j)
    for (size_t i = 0; i < std::min(rows, j + 1); ++i)
      total[i][j] = costs[i][j] + std::min(total[i][j - 1],
                                           i > 0 ? total[i - 1][j - 1] : kNone);
  std::vector<size_t> rowOf(columns);
  size_t i = rows - 1;
  for (size_t j = columns; j-- > 0;) {
    rowOf[j] = i;
    if (j > 0 && i > 0 && total[i - 1][j - 1] <= total[i][j - 1])
      --i;
  }
  return rowOf;
}

std::vector<Pair> pairsOf(const Costs &costs, bool inOrder) {
  const size_t from = costs.size(), to = costs.front().size();
  const bool isSplit = from <= to; // else several become one
  const Costs sides = isSplit ? costs : turned(costs);
  const auto rowOf = inOrder ? cheapestInOrder(sides) : cheapest(sides);
  std::vector<size_t> bestOf(sides.size(), rowOf.size());
  for (size_t j = 0; j < rowOf.size(); ++j)
    if (size_t &best = bestOf[rowOf[j]];
        best == rowOf.size() || sides[rowOf[j]][j] < sides[rowOf[j]][best])
      best = j;
  std::vector<Pair> pairs;
  for (size_t j = 0; j < rowOf.size(); ++j) {
    const bool isBest = bestOf[rowOf[j]] == j;
    pairs.push_back(isSplit ? Pair{rowOf[j], j, isBest, true}
                            : Pair{j, rowOf[j], true, isBest});
  }
  std::ranges::stable_sort(pairs, {}, &Pair::from);
  return pairs;
}

bool meet(const Bounds &a, const Bounds &b) {
  return a.least.x() < b.most.x() && b.least.x() < a.most.x() &&
         a.least.y() < b.most.y() && b.least.y() < a.most.y();
}

// Whether what lies over another in the end is drawn after it.
bool isInOrder(std::span<const Pair> pairs, std::span<const Looks> to) {
  std::vector<size_t> fromOf(to.size());
  for (const Pair &pair : pairs)
    if (pair.stays)
      fromOf[pair.to] = pair.from;
  for (size_t j = 1; j < to.size(); ++j)
    for (size_t under = 0; under < j; ++under) {
      const Bounds &a = to[under].bounds, &b = to[j].bounds;
      if (fromOf[under] > fromOf[j] && meet(a, b))
        return false;
    }
  return true;
}

} // namespace

// ── Where layers are ─────────────────────────────────────────────────────────

Placing Placing::of(const PhLayer &layer) {
  return {layer.position(), layer.scale(), layer.size(), layer.pivot(),
          layer.rotation()};
}
PhVectorTransform Placing::rect() const {
  return {size.x(),
          0.0f,
          0.0f,
          size.y(),
          -pivot.x() * size.x(),
          -pivot.y() * size.y()};
}
PhVectorTransform Placing::transform() const {
  return Transforms::joined(
      rect(), Transforms::placing({0.0f, 0.0f}, position,
                                  static_cast<float>(rotation), scale));
}

PhVectorTransform worldOf(const PhLayer &layer) {
  const PhMatrix4f m = layer.worldMatrix();
  return {m(0, 0), m(1, 0), m(0, 1), m(1, 1), m(0, 3), m(1, 3)};
}
PhVectorTransform placesOf(const PhLayer &layer) {
  return Transforms::joined(Placing::of(layer).rect(), worldOf(layer));
}

// ── Pieces ───────────────────────────────────────────────────────────────────

bool isClosed(const Shape &shape) {
  return shape.kind() != Shape::Kind::Path || shape.closed();
}

bool hasShapeUnder(const PhLayer &layer) {
  return std::ranges::any_of(layer.children(), [](const PhLayer *child) {
    return child->isActive() &&
           !child->getComponent<PhCanvasLayerComponent>() &&
           (child->getEnabledComponent<Shape>() || hasShapeUnder(*child));
  });
}

std::optional<std::vector<PhLayer *>> holesOf(const PhLayer &layer) {
  std::vector<PhLayer *> holes;
  const auto *merge = layer.getEnabledComponent<Merge>();
  if (!merge)
    return holes;
  if (merge->showsParts())
    return std::nullopt;
  for (PhLayer *child : layer.children()) {
    if (!child->isActive() || child->getComponent<PhCanvasLayerComponent>())
      continue;
    const Shape *shape = child->getEnabledComponent<Shape>();
    if (shape && isClosed(*shape) && !isModified(*child))
      holes.push_back(child);
    else if (shape || hasShapeUnder(*child))
      return std::nullopt;
  }
  if (!holes.empty() && merge->operation() != Merge::Operation::Subtract)
    return std::nullopt;
  return holes;
}

std::vector<PhLayer *> layersOf(PhObject &object) {
  auto *layer = dynamic_cast<PhLayer *>(PhTimelineOwner::nodeOf(&object));
  if (!layer)
    return {};
  if (layer->getEnabledComponent<Shape>())
    return {layer};
  return PhShapeMotions::shapesOf(object);
}

std::vector<Piece> piecesOf(PhLayer &layer) {
  if (auto plain = plainOf(layer))
    return {std::move(*plain)};
  return asDrawn(layer);
}

std::vector<Piece> asDrawn(PhLayer &layer) {
  Shape *shape = layer.getEnabledComponent<Shape>();
  if (!shape)
    return {};
  const bool isMade = std::ranges::any_of(
      layer.allComponents(), [](const PhLayerComponent *component) {
        const auto *modifier = dynamic_cast<const Modifier *>(component);
        return modifier && modifier->isEnabled() && !modifier->isRepeating() &&
               !dynamic_cast<const Merge *>(modifier);
      });
  if (!isMade)
    if (auto plain = plainOf(layer))
      return {std::move(*plain)};

  const PhVectorShape2d own = shape->asPath();
  const PhVector2f &size = layer.size();
  if (!(size.x() > 0.0f) || !(size.y() > 0.0f))
    return {{&layer, shape, own, {}, {}, true}};
  const PhVectorTransform back{1.0f / size.x(), 0.0f, 0.0f,
                               1.0f / size.y(), 0.0f, 0.0f};
  const auto drawn = [&](const PhVectorShape2d &outline) {
    PhVectorShape2d made = own;
    made.setOutline(outline.outline());
    return made.moved(back);
  };
  std::vector<Piece> pieces;
  std::vector<PhVectorShape2d> closed;
  for (PhVectorShape2d &outline : PhVectorShape2d::ofPath(madeOf(layer)))
    if (outline.closed())
      closed.push_back(std::move(outline));
    else
      pieces.push_back({&layer, shape, drawn(outline), {}, {}, true});
  if (closed.empty())
    return pieces;

  const auto islandsOf = [&] {
    std::vector<PhVectorPath> paths;
    for (const PhVectorShape2d &outline : closed)
      paths.push_back(outline.path());
    return PhShapeLayers::islandsOf(paths, PhOutlines::Rule::NonZero);
  };
  auto islands = closed.size() == 1
                     ? std::optional{std::vector<PhShapeLayers::Island>(1)}
                     : islandsOf();
  if (!islands) {
    // Where they cross they are not one in the other.
    PhVectorPath all;
    for (const PhVectorShape2d &outline : closed)
      PhPathEdits::append(all, outline.path(), Transforms::kIdentity);
    closed = PhVectorShape2d::ofPath(PhPathEdits::combined(
        std::span(&all, 1), PhPathEdits::Operation::Union, kTolerance));
    if (closed.empty())
      return pieces;
    islands = islandsOf();
  }
  if (!islands) {
    PH_LOG_WARN("{}: only the largest of its {} outlines takes part",
                layer.name(), closed.size());
    const auto largest = std::ranges::max_element(closed, {}, areaOf);
    islands = {{static_cast<size_t>(largest - closed.begin()), {}}};
  }
  for (const auto &island : *islands) {
    Piece &piece = pieces.emplace_back(
        Piece{&layer, shape, drawn(closed[island.outline]), {}, {}, true});
    for (const size_t hole : island.holes)
      piece.holes.push_back(drawn(closed[hole]));
  }
  return pieces;
}

// ── Which becomes which ──────────────────────────────────────────────────────

std::vector<Pair> paired(std::span<const Piece> from,
                         std::span<const Piece> to) {
  if (from.empty() || to.empty())
    return {};
  const auto after = looksOf(to);
  const Costs costs = costsOf(looksOf(from), after);
  auto pairs = pairsOf(costs, false);
  if (!isInOrder(pairs, after))
    pairs = pairsOf(costs, true);
  return pairs;
}

std::vector<int> pairedHoles(std::span<const PhVectorShape2d> from,
                             std::span<const PhVectorShape2d> to) {
  std::vector<int> places(from.size(), -1);
  if (from.empty() || to.empty())
    return places;
  Costs costs(from.size(), std::vector<float>(to.size()));
  const auto boundsOf = [](const PhVectorShape2d &shape) {
    return shape.path()
        .bounds(Transforms::kIdentity)
        .value_or(Bounds{{0.0f, 0.0f}, {0.0f, 0.0f}});
  };
  for (size_t i = 0; i < from.size(); ++i)
    for (size_t j = 0; j < to.size(); ++j) {
      const Bounds a = boundsOf(from[i]), b = boundsOf(to[j]);
      const float cost =
          (a.least - b.least).squaredNorm() + (a.most - b.most).squaredNorm();
      costs[i][j] = std::isfinite(cost) ? std::min(cost, kNever) : kNever;
    }
  if (from.size() <= to.size())
    return phCheapestAssignment(costs);
  const std::vector<int> back = phCheapestAssignment(turned(costs));
  for (size_t j = 0; j < back.size(); ++j)
    places[static_cast<size_t>(back[j])] = static_cast<int>(j);
  return places;
}

} // namespace PhMorphPieces
