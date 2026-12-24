#include "math/PhPolyline.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <utility>

namespace {

struct Place {
  double x = 0.0;
  double y = 0.0;
};

Place placeOf(const PhVector2f &point) { return {point.x(), point.y()}; }
PhVector2f pointOf(const Place &place) {
  return {static_cast<float>(place.x), static_cast<float>(place.y)};
}
Place between(const Place &a, const Place &b, double at) {
  return {std::lerp(a.x, b.x, at), std::lerp(a.y, b.y, at)};
}

// A line with how far along it each of its points is. A closed one has its
// first point again at the end.
struct Path {
  std::vector<Place> places;
  std::vector<double> along;

  Path(const PhPolyline::Points &points, bool closed) {
    const size_t count = points.size() + (closed && !points.empty() ? 1 : 0);
    places.reserve(count);
    along.reserve(count);
    for (size_t i = 0; i < count; ++i) {
      places.push_back(placeOf(points[i % points.size()]));
      along.push_back(i == 0 ? 0.0
                             : along.back() +
                                   std::hypot(places[i].x - places[i - 1].x,
                                              places[i].y - places[i - 1].y));
    }
  }
  double length() const { return along.empty() ? 0.0 : along.back(); }
  // The piece that `distance` is on.
  size_t pieceAt(double distance) const {
    const auto next = std::ranges::upper_bound(along, distance);
    return static_cast<size_t>(std::clamp<std::ptrdiff_t>(
        next - along.begin() - 1, 0,
        static_cast<std::ptrdiff_t>(along.size()) - 2));
  }
  Place at(double distance) const {
    const size_t i = pieceAt(distance);
    const double piece = along[i + 1] - along[i];
    return piece > 0.0
               ? between(places[i], places[i + 1],
                         std::clamp((distance - along[i]) / piece, 0.0, 1.0))
               : places[i];
  }
};

// The sum of all places of a line up to one of them, by which the average of
// any part of it is a difference.
class Sums {
public:
  Sums(const Path &path, bool closed) : _path(path), _closed(closed) {
    _sums.reserve(path.places.size());
    _sums.emplace_back();
    for (size_t i = 1; i < path.places.size(); ++i)
      _sums.push_back(onwards(_sums[i - 1], i - 1, path.places[i],
                              path.along[i] - path.along[i - 1]));
  }
  Place average(double from, double to) const {
    const Place a = upTo(from), b = upTo(to);
    const Place &origin = _path.places.front();
    return {origin.x + (b.x - a.x) / (to - from),
            origin.y + (b.y - a.y) / (to - from)};
  }

private:
  // From the first point, so that the numbers stay small.
  Place onwards(const Place &sum, size_t i, const Place &end,
                double way) const {
    const Place &origin = _path.places.front(), &start = _path.places[i];
    return {sum.x + ((start.x + end.x) * 0.5 - origin.x) * way,
            sum.y + ((start.y + end.y) * 0.5 - origin.y) * way};
  }
  Place upTo(double distance) const {
    double rounds = 0.0;
    if (_closed) {
      rounds = std::floor(distance / _path.length());
      distance -= rounds * _path.length();
    }
    const size_t i = _path.pieceAt(distance);
    const Place sum =
        onwards(_sums[i], i, _path.at(distance), distance - _path.along[i]);
    return {sum.x + _sums.back().x * rounds, sum.y + _sums.back().y * rounds};
  }

  const Path &_path;
  bool _closed;
  std::vector<Place> _sums;
};

double distanceTo(const Place &p, const Place &a, const Place &b) {
  const double x = b.x - a.x, y = b.y - a.y;
  const double square = x * x + y * y;
  const double at =
      square > 0.0
          ? std::clamp(((p.x - a.x) * x + (p.y - a.y) * y) / square, 0.0, 1.0)
          : 0.0;
  return std::hypot(p.x - a.x - x * at, p.y - a.y - y * at);
}

} // namespace

namespace PhPolyline {

double length(const Points &points, bool closed) {
  return Path(points, closed).length();
}

Points smoothed(const Points &points, bool closed, float radius) {
  if (points.size() < 3 || !(radius > 0.0f))
    return points;
  const Path path(points, closed);
  const double whole = path.length();
  // The average of the whole line is the most there is.
  const double most = std::min(static_cast<double>(radius), whole * 0.5);
  if (!(most > whole * 1e-9))
    return points;
  const Sums sums(path, closed);
  const auto place = [&](double distance) {
    const double reach =
        closed ? most : std::min({most, distance, whole - distance});
    return pointOf(reach > whole * 1e-9
                       ? sums.average(distance - reach, distance + reach)
                       : path.at(distance));
  };
  // Four to a radius are round.
  const double room = static_cast<double>(
      MostPoints - std::min(MostPoints - 1, path.places.size()));
  const double step = std::max(most * 0.25, whole / room);
  Points made;
  for (size_t i = 0; i + 1 < path.places.size(); ++i) {
    const double way = path.along[i + 1] - path.along[i];
    const auto steps =
        static_cast<size_t>(std::max(std::ceil(way / step), 1.0));
    for (size_t k = 0; k < steps; ++k)
      made.push_back(place(path.along[i] + way * static_cast<double>(k) /
                                               static_cast<double>(steps)));
  }
  if (!closed)
    made.push_back(points.back());
  return made;
}

Points simplified(const Points &points, bool closed, float tolerance) {
  if (points.size() < 3 || !(tolerance > 0.0f))
    return points;
  const Path path(points, closed);
  std::vector<uint8_t> isKept(path.places.size(), 0);
  // What is between two that are kept, still to be looked at.
  std::vector<std::pair<size_t, size_t>> parts;
  const auto keep = [&](size_t from, size_t to) {
    isKept[from] = isKept[to] = 1;
    parts.emplace_back(from, to);
  };
  if (closed) {
    // Its first point is one like all others: it begins with two that are far
    // from one another.
    const auto furthestFrom = [&](size_t from) {
      size_t furthest = from;
      double most = 0.0;
      for (size_t i = 0; i < points.size(); ++i)
        if (const double away =
                std::hypot(path.places[i].x - path.places[from].x,
                           path.places[i].y - path.places[from].y);
            away > most) {
          most = away;
          furthest = i;
        }
      return furthest;
    };
    const size_t one = furthestFrom(0);
    const size_t other = furthestFrom(one);
    if (one == other)
      return {points.front()};
    // The part over the end is looked at as if the line were longer.
    const auto [first, last] = std::minmax(one, other);
    keep(first, last);
    isKept.resize(points.size() + first + 1, 0);
    keep(last, points.size() + first);
  } else {
    keep(0, points.size() - 1);
  }
  const auto placeAt = [&](size_t i) -> const Place & {
    return path.places[i < points.size() ? i : i - points.size()];
  };
  while (!parts.empty()) {
    const auto [from, to] = parts.back();
    parts.pop_back();
    size_t furthest = from;
    double most = tolerance;
    for (size_t i = from + 1; i < to; ++i)
      if (const double away =
              distanceTo(placeAt(i), placeAt(from), placeAt(to));
          away > most) {
        most = away;
        furthest = i;
      }
    if (furthest == from)
      continue;
    keep(from, furthest);
    keep(furthest, to);
  }
  Points made;
  for (size_t i = 0; i < points.size(); ++i)
    if (isKept[i] ||
        (i + points.size() < isKept.size() && isKept[i + points.size()]))
      made.push_back(points[i]);
  return made;
}

Points resampled(const Points &points, bool closed, size_t count) {
  count = std::min(count, MostPoints);
  if (points.empty() || count == 0)
    return {};
  const Path path(points, closed);
  if (count == 1 || !(path.length() > 0.0))
    return Points(count, points.front());
  const size_t pieces = closed ? count : count - 1;
  Points made;
  made.reserve(count);
  for (size_t i = 0; i < count; ++i)
    made.push_back(
        !closed && i == pieces
            ? points.back()
            : pointOf(path.at(path.length() * static_cast<double>(i) /
                              static_cast<double>(pieces))));
  return made;
}

size_t countFor(const Points &points, bool closed, float spacing) {
  const double whole = length(points, closed);
  if (!(whole > 0.0) || !(spacing > 0.0f))
    return points.empty() ? 0 : 1;
  // Less than three are no way round.
  const double least = closed ? 3.0 : 1.0;
  const double pieces = std::clamp(std::round(whole / spacing), least,
                                   static_cast<double>(MostPoints - 1));
  return static_cast<size_t>(pieces) + (closed ? 0 : 1);
}

std::vector<float> turns(const Points &points, bool closed) {
  const size_t count = points.size();
  if (count == 0)
    return {};
  // The way of each piece, at length 1. Points in the same place have the way
  // of what is before them, or else of what is after.
  const size_t pieces = closed ? count : count - 1;
  std::vector<Place> ways(pieces);
  std::vector<uint8_t> known(pieces, 0);
  for (size_t i = 0; i < pieces; ++i) {
    const Place a = placeOf(points[i]), b = placeOf(points[(i + 1) % count]);
    if (const double way = std::hypot(b.x - a.x, b.y - a.y); way > 0.0) {
      ways[i] = {(b.x - a.x) / way, (b.y - a.y) / way};
      known[i] = 1;
    }
  }
  // Once more round when closed, where the first may follow from the last.
  for (size_t i = 1; i < pieces * (closed ? 2 : 1); ++i)
    if (const size_t to = i % pieces, from = (i - 1) % pieces;
        !known[to] && known[from]) {
      ways[to] = ways[from];
      known[to] = 1;
    }
  for (size_t i = pieces; i-- > 1;)
    if (!known[i - 1] && known[i]) {
      ways[i - 1] = ways[i];
      known[i - 1] = 1;
    }
  std::vector<float> made(count, 0.0f);
  if (pieces == 0)
    return made;
  for (size_t i = 0; i < count; ++i) {
    const Place &in = ways[i > 0 ? i - 1 : closed ? pieces - 1 : 0];
    const Place &out = ways[std::min(i, pieces - 1)];
    Place way{in.x + out.x, in.y + out.y};
    if (std::hypot(way.x, way.y) < 1e-6)
      way = out; // it turns back
    made[i] =
        static_cast<float>(std::atan2(way.y, way.x) * 180.0 / std::numbers::pi);
  }
  return made;
}

} // namespace PhPolyline
