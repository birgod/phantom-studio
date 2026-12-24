#include "core/PhVectorDocument.hpp"

#include <algorithm>
#include <cmath>
#include <span>
#include <utility>

namespace {

using PhOutlines::Outline;
using PhVectorTransforms::joined;
using PhVectorTransforms::moved;
using Node = PhVectorDocument::Node;
using Clip = PhVectorDocument::Clip;
using Way = PhVectorPicture::Shape::Way;

// Points of clips all shapes together are cut with: past them a file is made to
// take forever, and its shapes stay whole.
constexpr size_t kMostCut = 20'000'000;
// And sides of ways asked where they cross the sides of a clip: ways past them
// are not there.
constexpr size_t kMostSides = 1'000'000'000;

std::vector<Outline> outlinesOf(std::vector<PhVectorPath::Line> lines) {
  std::vector<Outline> result;
  result.reserve(lines.size());
  for (PhVectorPath::Line &line : lines)
    result.push_back(std::move(line.points));
  return result;
}

// The parts of a side, from 0 to 1 along it, that are kept.
using Spans = std::vector<std::pair<float, float>>;

// What of a way is kept, which it can leave and come back to. `spansOf` says it
// of a side, and `keeps` of a single point.
template <typename SpansOf, typename Keeps>
void cutWay(std::vector<Way> &ways, Way way, SpansOf spansOf, Keeps keeps) {
  if (way.points.size() < 2) {
    if (!way.points.empty() && keeps(way.points.front()))
      ways.push_back(std::move(way));
    return;
  }
  Outline line = way.points;
  if (way.closed)
    line.push_back(line.front());
  std::vector<Way> pieces;
  bool goesOn = false; // the piece before ends where this one begins
  bool isWhole = true;
  for (size_t i = 1; i < line.size(); ++i) {
    const PhVector2f from = line[i - 1];
    const PhVector2f along(line[i] - from);
    const Spans spans = spansOf(from, line[i]);
    if (spans.size() != 1 || spans[0].first > 0.0f || spans[0].second < 1.0f)
      isWhole = false;
    if (spans.empty())
      goesOn = false;
    for (const auto &[enters, leaves] : spans) {
      if (!goesOn || enters > 0.0f)
        pieces.push_back({{PhVector2f(from + along * enters)}, false});
      pieces.back().points.push_back(
          leaves >= 1.0f ? line[i] : PhVector2f(from + along * leaves));
      goesOn = leaves >= 1.0f;
    }
  }
  if (isWhole) {
    ways.push_back(std::move(way));
    return;
  }
  // One that goes round was begun somewhere within, not at an end.
  if (way.closed && goesOn && pieces.size() > 1 &&
      pieces.front().points.front() == pieces.back().points.back()) {
    pieces.back().points.insert(pieces.back().points.end(),
                                pieces.front().points.begin() + 1,
                                pieces.front().points.end());
    pieces.erase(pieces.begin());
  }
  std::ranges::move(pieces, std::back_inserter(ways));
}

std::vector<Way> waysOnPage(Way way, const PhVector2f &page) {
  std::vector<Way> ways;
  cutWay(
      ways, std::move(way),
      [&](const PhVector2f &from, const PhVector2f &to) {
        float enters = 0.0f, leaves = 1.0f;
        for (int axis = 0; axis < 2; ++axis) {
          const float along = to[axis] - from[axis];
          if (along == 0.0f) {
            if (from[axis] < 0.0f || from[axis] > page[axis])
              return Spans{};
            continue;
          }
          const float a = -from[axis] / along;
          const float b = (page[axis] - from[axis]) / along;
          enters = std::max(enters, std::min(a, b));
          leaves = std::min(leaves, std::max(a, b));
        }
        return enters < leaves ? Spans{{enters, leaves}} : Spans{};
      },
      [&](const PhVector2f &p) {
        return p.x() >= 0.0f && p.y() >= 0.0f && p.x() <= page.x() &&
               p.y() <= page.y();
      });
  return ways;
}

std::vector<Way> waysWithin(Way way, std::span<const Outline> outlines,
                            const PhOutlines::Inside &inside) {
  std::vector<Way> ways;
  cutWay(
      ways, std::move(way),
      [&](const PhVector2f &from, const PhVector2f &to) {
        // Where it crosses a line, and whether it is inside between those.
        std::vector<float> places{0.0f, 1.0f};
        const PhVector2f along(to - from);
        for (const Outline &outline : outlines)
          for (size_t i = 0; i < outline.size(); ++i) {
            const PhVector2f &a = outline[i];
            const PhVector2f side(outline[(i + 1) % outline.size()] - a);
            const float turn = along.x() * side.y() - along.y() * side.x();
            if (turn == 0.0f)
              continue;
            const PhVector2f apart(a - from);
            const float t =
                (apart.x() * side.y() - apart.y() * side.x()) / turn;
            const float u =
                (apart.x() * along.y() - apart.y() * along.x()) / turn;
            if (t > 0.0f && t < 1.0f && u >= 0.0f && u <= 1.0f)
              places.push_back(t);
          }
        std::ranges::sort(places);
        Spans spans;
        for (size_t i = 1; i < places.size(); ++i) {
          const float a = places[i - 1], b = places[i];
          if (!(b > a) ||
              !inside.contains(PhVector2f(from + along * ((a + b) * 0.5f))))
            continue;
          if (!spans.empty() && spans.back().second == a)
            spans.back().second = b;
          else
            spans.push_back({a, b});
        }
        return spans;
      },
      [&](const PhVector2f &p) { return inside.contains(p); });
  return ways;
}

// The nodes in turn, down to the shapes, onto the page.
class Flattening {
public:
  Flattening(PhVectorPicture &picture) : _picture(picture) {
    const float width = picture.size.x(), height = picture.size.y();
    // An eighth of a pixel where it fills a screen of 4K.
    _tolerance = std::max(width, height) / 30000.0f;
    _page = {{{0.0f, 0.0f}, {width, 0.0f}, {width, height}, {0.0f, height}}};
  }

  // What is left by all the clips around it.
  struct Cut {
    std::vector<Outline> outlines;
    PhOutlines::Inside inside;
    size_t points = 0;
    explicit Cut(std::vector<Outline> made)
        : outlines(std::move(made)), inside(outlines) {
      for (const Outline &outline : outlines)
        points += outline.size();
    }
  };

  void add(const Node &node, const PhVectorTransform &around, float opacity,
           std::shared_ptr<const Cut> cut) {
    const PhVectorTransform m = joined(node.transform, around);
    opacity *= node.opacity;
    if (!(opacity > 0.0f))
      return;
    if (node.clip) {
      const size_t costs =
          node.clip->pointCount() * 8 + (cut ? cut->points : 0);
      if (_cutPoints + costs < kMostCut) {
        _cutPoints += costs;
        auto outlines = node.clip->outlines(m, _tolerance);
        if (cut)
          outlines = PhOutlines::common(outlines, cut->outlines);
        if (outlines.empty())
          return;
        cut = std::make_shared<const Cut>(std::move(outlines));
      }
    }
    for (const Node &child : node.children)
      add(child, m, opacity, cut);
    if (!node.path.steps.empty())
      shape(node, m, opacity, cut.get());
  }

private:
  bool put(std::vector<Outline> outlines, PhVectorPaint paint, const Cut *cut,
           std::vector<Way> ways = {}) {
    // What is off the page is not seen.
    const PhVector2f &size = _picture.size;
    if (std::ranges::any_of(outlines, [&](const Outline &outline) {
          return std::ranges::any_of(outline, [&](const PhVector2f &p) {
            return p.x() < 0.0f || p.y() < 0.0f || p.x() > size.x() ||
                   p.y() > size.y();
          });
        }))
      outlines = PhOutlines::common(outlines, _page);
    if (cut && !outlines.empty()) {
      outlines = PhOutlines::common(outlines, cut->outlines);
      std::vector<Way> within;
      for (Way &way : ways)
        if (_sides += way.points.size() * cut->points; _sides < kMostSides)
          std::ranges::move(
              waysWithin(std::move(way), cut->outlines, cut->inside),
              std::back_inserter(within));
      ways = std::move(within);
    }
    if (outlines.empty())
      return false;
    _picture.shapes.push_back(
        {std::move(outlines), std::move(paint), std::move(ways)});
    return true;
  }

  // As the page has it; nothing where none of it is seen.
  static std::optional<PhVectorPaint>
  paintOf(const std::optional<PhVectorDocument::Paint> &paint,
          const PhVectorTransform &m, float opacity) {
    if (!paint)
      return std::nullopt;
    PhVectorPaint result = *paint;
    result.color.a *= opacity;
    for (PhVectorPaint::Stop &stop : result.stops)
      stop.color.a *= opacity;
    if (result.kind != PhVectorPaint::Kind::Solid) {
      const auto back = PhVectorTransforms::inverted(m);
      if (!back || result.stops.empty())
        return std::nullopt;
      result.toGradient = joined(*back, result.toGradient);
    }
    if (!(result.mostOpacity() > 0.0f))
      return std::nullopt;
    return result;
  }

  void shape(const Node &node, const PhVectorTransform &m, float opacity,
             const Cut *cut) {
    if (cut) {
      _cutPoints += cut->points * 2;
      if (_cutPoints > kMostCut)
        cut = nullptr;
    }
    bool isFilled = false;
    if (auto paint = paintOf(node.fill, m, opacity))
      isFilled = put(PhOutlines::enclosed(
                         outlinesOf(node.path.lines(m, _tolerance)), node.rule),
                     std::move(*paint), cut);
    const size_t fill = _picture.shapes.size() - 1;
    auto paint = paintOf(node.stroke, m, opacity);
    const float scale = PhVectorTransforms::scaleOf(m);
    if (!paint || !(node.pen.width > 0.0f) || !(scale > 0.0f) ||
        !std::isfinite(scale))
      return;

    // The pen is in the places of the path: one that is stretched draws a line
    // stretched.
    PhVectorPen pen = node.pen;
    pen.tolerance = _tolerance / scale;
    const bool isMirrored = m[0] * m[3] - m[1] * m[2] < 0.0f;
    std::vector<Outline> drawn;
    std::vector<Way> ways;
    const auto draw = [&](const Outline &line, bool closed) {
      auto made = PhOutlines::stroke(line, closed, pen);
      if (made.empty())
        return;
      for (Outline &outline : made) {
        for (PhVector2f &p : outline)
          p = moved(m, p);
        if (isMirrored)
          std::ranges::reverse(outline);
      }
      std::ranges::move(made, std::back_inserter(drawn));
      Way way;
      for (const PhVector2f &each : line)
        if (const PhVector2f p = moved(m, each);
            std::isfinite(p.x()) && std::isfinite(p.y()) &&
            (way.points.empty() || p != way.points.back()))
          way.points.push_back(p);
      while (closed && way.points.size() > 1 &&
             way.points.front() == way.points.back())
        way.points.pop_back();
      way.closed = closed && way.points.size() > 2;
      std::ranges::move(waysOnPage(std::move(way), _picture.size),
                        std::back_inserter(ways));
    };
    for (const PhVectorPath::Line &line :
         node.path.lines(PhVectorTransforms::kIdentity, pen.tolerance)) {
      if (pen.dashes.empty())
        draw(line.points, line.closed);
      else
        for (const Outline &piece : PhOutlines::dashed(
                 line.points, line.closed, pen.dashes, pen.dashOffset))
          draw(piece, false);
    }
    if (put(drawn.size() > 1 ? PhOutlines::enclosed(drawn) : std::move(drawn),
            std::move(*paint), cut, std::move(ways)) &&
        isFilled)
      _picture.shapes[fill].edged = true;
  }

  PhVectorPicture &_picture;
  float _tolerance = 0.0f;
  std::vector<Outline> _page;
  size_t _cutPoints = 0, _sides = 0;
};

// How many paints lie over one another in it, or nothing where shapes alone do
// not say how it looks.
std::optional<size_t> paintsOf(const Node &node) {
  if (!(node.opacity > 0.0f))
    return 0;
  if (node.mask || node.blur.x() > 0.0f || node.blur.y() > 0.0f)
    return std::nullopt;
  size_t count = 0;
  if (!node.path.steps.empty())
    for (const auto *paint : {&node.fill, &node.stroke}) {
      if (!*paint)
        continue;
      ++count;
      if ((*paint)->kind == PhVectorPaint::Kind::Radial &&
          ((*paint)->focal != PhVector2f(0.0f, 0.0f) ||
           (*paint)->focalRadius > 0.0f))
        return std::nullopt;
    }
  for (const Node &child : node.children) {
    const auto more = paintsOf(child);
    if (!more)
      return std::nullopt;
    count += *more;
  }
  if (node.opacity < 1.0f && count > 1)
    return std::nullopt;
  return count;
}

} // namespace

std::vector<Outline>
PhVectorDocument::Clip::outlines(const PhVectorTransform &m,
                                 float tolerance) const {
  std::vector<Outline> all;
  for (const Part &part : parts) {
    const PhVectorTransform own = joined(part.transform, m);
    auto made = PhOutlines::enclosed(
        outlinesOf(part.path.lines(own, tolerance)), part.rule);
    if (part.clip && !made.empty())
      made = PhOutlines::common(made, part.clip->outlines(own, tolerance));
    std::ranges::move(made, std::back_inserter(all));
  }
  if (parts.size() > 1)
    all = PhOutlines::enclosed(all);
  if (also && !all.empty())
    all = PhOutlines::common(all, also->outlines(m, tolerance));
  return all;
}

size_t PhVectorDocument::Clip::pointCount() const {
  size_t count = also ? also->pointCount() : 0;
  for (const Part &part : parts)
    count +=
        part.path.points.size() + (part.clip ? part.clip->pointCount() : 0);
  return count;
}

std::optional<PhVectorPath::Bounds>
PhVectorDocument::Node::bounds(const PhVectorTransform &m) const {
  auto result = path.bounds(m);
  for (const Node &child : children) {
    const auto other = child.bounds(joined(child.transform, m));
    if (!other)
      continue;
    if (!result) {
      result = other;
      continue;
    }
    result->least = {std::min(result->least.x(), other->least.x()),
                     std::min(result->least.y(), other->least.y())};
    result->most = {std::max(result->most.x(), other->most.x()),
                    std::max(result->most.y(), other->most.y())};
  }
  return result;
}

PhVectorPicture PhVectorDocument::picture() const {
  PhVectorPicture picture;
  picture.size = size;
  Flattening(picture).add(root, PhVectorTransforms::kIdentity, 1.0f, nullptr);
  return picture;
}

bool PhVectorDocument::isAllInPicture() const {
  return paintsOf(root).has_value();
}
