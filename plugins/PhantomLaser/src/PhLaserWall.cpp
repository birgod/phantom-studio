#include "PhLaserWall.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace {

// A piece of a line is no longer than this, across the whole square as 2.
constexpr float kPiece = 0.02f;

PhVector2f inSquare(const PhVector2f &place) {
  return {std::clamp(place.x(), -1.0f, 1.0f),
          std::clamp(place.y(), -1.0f, 1.0f)};
}

// Between which two of `count` places something is, and how far on its way from
// the first to the second.
std::pair<int, float> between(float at, int count) {
  const float along = at * static_cast<float>(count - 1);
  const int first = std::clamp(static_cast<int>(along), 0, count - 2);
  return {first, along - static_cast<float>(first)};
}

// How much each of the four places around counts (Catmull and Rom's spline).
struct Shares {
  float of[4];
  Shares(float t, bool isRound) : of{0.0f, 1.0f - t, t, 0.0f} {
    if (!isRound)
      return;
    of[0] = ((2.0f - t) * t - 1.0f) * t * 0.5f;
    of[1] = ((3.0f * t - 5.0f) * t * t + 2.0f) * 0.5f;
    of[2] = ((4.0f - 3.0f * t) * t + 1.0f) * t * 0.5f;
    of[3] = (t - 1.0f) * t * t * 0.5f;
  }
};

// Past the first and the last it goes on as it did.
template <typename At>
PhVector2f mixed(const Shares &s, int count, int i, At at) {
  const PhVector2f from = at(i), to = at(i + 1);
  const PhVector2f before = i > 0 ? at(i - 1) : PhVector2f(from * 2.0f - to);
  const PhVector2f after =
      i + 2 < count ? at(i + 2) : PhVector2f(to * 2.0f - from);
  return before * s.of[0] + from * s.of[1] + to * s.of[2] + after * s.of[3];
}

} // namespace

bool PhLaserWall::isFlat() const {
  return std::ranges::all_of(moves, [](const PhVector2f &move) {
    return move.x() == 0.0f && move.y() == 0.0f;
  });
}

PhLaserWall PhLaserWall::mended() const {
  PhLaserWall wall = *this;
  wall.columns = std::clamp(columns, 2, Most);
  wall.rows = std::clamp(rows, 2, Most);
  const auto count = static_cast<size_t>(wall.columns * wall.rows);
  if (wall.columns != columns || wall.rows != rows || moves.size() != count)
    wall.moves.assign(count, PhVector2f{0.0f, 0.0f});
  for (PhVector2f &move : wall.moves)
    move = std::isfinite(move.x()) && std::isfinite(move.y())
               ? inSquare(move)
               : PhVector2f{0.0f, 0.0f};
  return wall;
}

PhLaserWall PhLaserWall::withGrid(int columns, int rows) const {
  PhLaserWall wall;
  wall.columns = std::clamp(columns, 2, Most);
  wall.rows = std::clamp(rows, 2, Most);
  wall.isRound = isRound;
  wall.moves.clear();
  for (int row = 0; row < wall.rows; ++row)
    for (int column = 0; column < wall.columns; ++column) {
      const PhVector2f place = wall.placeOf(column, row);
      wall.moves.push_back((*this)(place)-place);
    }
  return wall.mended();
}

PhVector2f PhLaserWall::placeOf(int column, int row) const {
  return {2.0f * static_cast<float>(column) / static_cast<float>(columns - 1) -
              1.0f,
          1.0f - 2.0f * static_cast<float>(row) / static_cast<float>(rows - 1)};
}

PhVector2f PhLaserWall::moveOf(int column, int row) const {
  return moves[static_cast<size_t>(row * columns + column)];
}

PhVector2f PhLaserWall::operator()(const PhVector2f &place) const {
  const PhVector2f in = inSquare(place);
  const auto [column, across] = between((in.x() + 1.0f) * 0.5f, columns);
  const auto [row, down] = between((1.0f - in.y()) * 0.5f, rows);
  const Shares x(across, isRound), y(down, isRound);
  return place + mixed(y, rows, row, [&, column = column](int r) {
           return mixed(x, columns, column,
                        [&](int c) { return moveOf(c, r); });
         });
}

void PhLaserWall::divide(std::vector<float> &out, const PhVector2f &a,
                         const PhVector2f &b) const {
  // Where it crosses the grid, which the edge of the square is a part of. From
  // one such place to the next it is either in the square or beside it.
  std::vector<float> crossings;
  const auto cross = [&](float from, float to, float line) {
    if (const float t = (line - from) / (to - from); t > 0.0f && t < 1.0f)
      crossings.push_back(t);
  };
  for (int column = 0; column < columns; ++column)
    cross(a.x(), b.x(), placeOf(column, 0).x());
  for (int row = 0; row < rows; ++row)
    cross(a.y(), b.y(), placeOf(0, row).y());
  std::ranges::sort(crossings);
  crossings.push_back(1.0f);

  const auto at = [&](float t) {
    return inSquare({std::lerp(a.x(), b.x(), t), std::lerp(a.y(), b.y(), t)});
  };
  float from = 0.0f;
  for (const float to : crossings) {
    // What goes on far outside stays at the same place of the edge.
    const PhVector2f way = at(to) - at(from);
    const int pieces = std::max(
        1, static_cast<int>(std::ceil(std::hypot(way.x(), way.y()) / kPiece)));
    for (int i = 1; i < pieces; ++i)
      out.push_back(std::lerp(
          from, to, static_cast<float>(i) / static_cast<float>(pieces)));
    out.push_back(to);
    from = to;
  }
}

PhLaserLines phLaserGrid(const PhLaserWall &wall, int column, int row) {
  const std::vector<PhColor> white = {PhColor(1.0f, 1.0f, 1.0f, 1.0f)};
  PhLaserLines lines;
  for (int c = 0; c < wall.columns; ++c)
    lines.push_back(
        {{wall.placeOf(c, 0), wall.placeOf(c, wall.rows - 1)}, white, false});
  for (int r = 0; r < wall.rows; ++r)
    lines.push_back({{wall.placeOf(0, r), wall.placeOf(wall.columns - 1, r)},
                     white,
                     false});
  const PhVector2f middle =
      wall.placeOf(std::clamp(column, 0, wall.columns - 1),
                   std::clamp(row, 0, wall.rows - 1));
  const float radius =
      0.5f / static_cast<float>(std::max({wall.columns, wall.rows, 5}));
  std::vector<PhVector2f> ring;
  constexpr int kSides = 24;
  for (int i = 0; i < kSides; ++i) {
    const float angle = 2.0f * std::numbers::pi_v<float> *
                        static_cast<float>(i) / static_cast<float>(kSides);
    ring.emplace_back(middle.x() + radius * std::cos(angle),
                      middle.y() + radius * std::sin(angle));
  }
  lines.push_back({std::move(ring), white, true});
  return lines;
}
