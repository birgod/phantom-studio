#include "core/PhViewOccluders.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace {

// More make it no better, only slower.
constexpr float kMostSamples = 2048.0f * 1152.0f;

} // namespace

PhViewOccluders::PhViewOccluders(const PhMatrix4f &viewProjection, float width,
                                 float height)
    : _toView(viewProjection) {
  if (!(width >= 1.0f) || !(height >= 1.0f))
    return;
  while (width * _scale * height * _scale > kMostSamples)
    _scale *= 0.5f;
  _width = std::max(1, static_cast<int>(width * _scale));
  _height = std::max(1, static_cast<int>(height * _scale));
  _hasPerspective = std::abs(viewProjection(3, 0)) +
                        std::abs(viewProjection(3, 1)) +
                        std::abs(viewProjection(3, 2)) >
                    1e-12f;
}

void PhViewOccluders::add(std::span<const PhMesh3d::Vertex> vertices,
                          std::span<const uint32_t> indices,
                          const PhMatrix4f &world, Faces faces) {
  if (_width == 0)
    return;
  const Eigen::Matrix4f transform = (_toView * world).toEigen();
  // A place in clip space is cut at the plane the depth begins at. What is
  // nearer is drawn, all at one depth, and so is what is too far: neither hides
  // the other for certain.
  constexpr float kLeast = 1e-6f; // of w
  const auto isIn = [](const Eigen::Vector4f &p) {
    return p.z() >= 0.0f && p.w() > kLeast;
  };
  const auto corner = [&](const Eigen::Vector4f &at) {
    const double w = at.w();
    return Corner{(at.x() / w * 0.5 + 0.5) * _width,
                  (0.5 - at.y() / w * 0.5) * _height,
                  _hasPerspective ? 1.0 / w : -at.z() / w};
  };
  // Where one is that is not in the picture.
  enum : uint8_t {
    Left = 1,
    Right = 2,
    Below = 4,
    Above = 8,
    Before = 16,
    Never = 32 // drawn
  };
  struct Place {
    Eigen::Vector4f at;
    Corner corner; // unless it is before it
    uint8_t is;
  };
  std::vector<Place> places(vertices.size());
  for (size_t i = 0; i < vertices.size(); ++i) {
    const PhVector3f &from = vertices[i].position;
    Place &place = places[i];
    const Eigen::Vector4f p =
        transform * Eigen::Vector4f(from.x(), from.y(), from.z(), 1.0f);
    place.at = p;
    place.is = static_cast<uint8_t>(
        (p.x() < -p.w() ? Left : 0) | (p.x() > p.w() ? Right : 0) |
        (p.y() < -p.w() ? Below : 0) | (p.y() > p.w() ? Above : 0) |
        (isIn(p) ? 0 : Before) | (p.allFinite() && p.z() <= p.w() ? 0 : Never));
    if (!(place.is & (Before | Never)))
      place.corner = corner(p);
  }
  for (size_t i = 0; i + 2 < indices.size(); i += 3) {
    if (std::max({indices[i], indices[i + 1], indices[i + 2]}) >= places.size())
      continue;
    const std::array<const Place *, 3> in{
        &places[indices[i]], &places[indices[i + 1]], &places[indices[i + 2]]};
    const int any = in[0]->is | in[1]->is | in[2]->is;
    if ((any & Never) ||
        (in[0]->is & in[1]->is & in[2]->is & (Left | Right | Below | Above)))
      continue;
    if (!(any & Before)) {
      add(in[0]->corner, in[1]->corner, in[2]->corner, faces);
      continue;
    }
    std::array<Corner, 4> out;
    size_t count = 0;
    for (size_t k = 0; k < 3; ++k) {
      const Eigen::Vector4f &from = in[k]->at;
      const Eigen::Vector4f &to = in[(k + 1) % 3]->at;
      if (isIn(from))
        out[count++] = corner(from);
      if (isIn(from) != isIn(to)) {
        const Eigen::Vector4f at =
            from + (to - from) * (from.z() / (from.z() - to.z()));
        if (!at.allFinite() || !(at.w() > kLeast)) {
          count = 0;
          break;
        }
        out[count++] = corner(at);
      }
    }
    for (size_t k = 2; k < count; ++k)
      add(out[0], out[k - 1], out[k], faces);
  }
}

void PhViewOccluders::add(const Corner &a, const Corner &b, const Corner &c,
                          Faces faces) {
  const double abx = b.x - a.x, aby = b.y - a.y;
  const double acx = c.x - a.x, acy = c.y - a.y;
  const double area = abx * acy - aby * acx; // clockwise when positive
  if (!(std::abs(area) > 1e-9) || (faces == Faces::Front && area < 0.0) ||
      (faces == Faces::Back && area > 0.0))
    return;
  const double ab = b.nearness - a.nearness, ac = c.nearness - a.nearness;
  const double across = (ab * acy - ac * aby) / area;
  const double down = (ac * abx - ab * acx) / area;
  Triangle &made = _triangles.emplace_back();
  made.corners[0] = a;
  made.corners[1] = b;
  made.corners[2] = c;
  std::ranges::sort(made.corners, {}, [](const Corner &corner) {
    return std::pair(corner.y, corner.x);
  });
  const auto slope = [&](int from, int to) {
    const Corner &above = made.corners[from], &below = made.corners[to];
    return below.y > above.y ? (below.x - above.x) / (below.y - above.y) : 0.0;
  };
  made.slopes[0] = slope(0, 2);
  made.slopes[1] = slope(0, 1);
  made.slopes[2] = slope(1, 2);
  made.across = static_cast<float>(across);
  made.down = static_cast<float>(down);
  // Taken in the middle of a sample, and good for all of it.
  made.base = static_cast<float>(a.nearness - across * (a.x - 0.5) -
                                 down * (a.y - 0.5) -
                                 0.5 * (std::abs(across) + std::abs(down)));
}

void PhViewOccluders::draw() {
  _isEmpty = true;
  if (_triangles.empty())
    return;
  _tilesAcross = (_width + kTile - 1) / kTile;
  _tilesDown = (_height + kTile - 1) / kTile;
  _tiles.assign(static_cast<size_t>(_tilesAcross) * _tilesDown, kFar);

  // By the first row of tiles each is in, row after row.
  const auto rowOf = [&](double y) {
    return std::clamp(
        static_cast<int>(std::floor(std::clamp(y, -1.0, _height + 1.0))) /
            kTile,
        0, _tilesDown - 1);
  };
  std::vector<uint32_t> firsts(_tilesDown + 1, 0);
  for (const Triangle &each : _triangles)
    ++firsts[rowOf(each.corners[0].y) + 1];
  for (int row = 0; row < _tilesDown; ++row)
    firsts[row + 1] += firsts[row];
  std::vector<uint32_t> order(_triangles.size());
  {
    std::vector<uint32_t> next(firsts.begin(), firsts.end() - 1);
    for (uint32_t i = 0; i < _triangles.size(); ++i)
      order[next[rowOf(_triangles[i].corners[0].y)]++] = i;
  }

  // A wall covers most of its tiles all over: one number for those, and samples
  // only where an edge goes through, a tile's one after another.
  using Tile = Eigen::Array<float, kTile, kTile>;
  using Line = Eigen::Array<float, kTile, 1>;
  const Line steps = Line::LinSpaced(0.0f, kTile - 1.0f);
  // The least of a line and these is the line from a sample on, or up to one,
  // and nothing elsewhere.
  std::array<Line, kTile + 1> from, upTo;
  for (int at = 0; at <= kTile; ++at)
    for (int i = 0; i < kTile; ++i) {
      from[at](i) = i >= at ? -kFar : kFar;
      upTo[at](i) = i < at ? -kFar : kFar;
    }
  std::vector<Tile> samples(_tilesAcross);
  std::vector<uint8_t> hasSamples(_tilesAcross);
  std::vector<uint32_t> open;
  for (int row = 0; row < _tilesDown; ++row) {
    open.insert(open.end(), order.begin() + firsts[row],
                order.begin() + firsts[row + 1]);
    if (open.empty())
      continue;
    std::ranges::fill(hasSamples, uint8_t{0});
    float *const tiles =
        _tiles.data() + static_cast<size_t>(row) * _tilesAcross;
    const int top = row * kTile;
    const int lines = std::min(kTile, _height - top);
    for (const uint32_t at : open) {
      const Triangle &each = _triangles[at];
      const Corner *const c = each.corners;
      // From which sample to which it goes in each line.
      std::array<int, kTile> begins{}, ends{};
      int begin = _width, end = 0;       // of any
      int allBegin = 0, allEnd = _width; // of every one
      for (int line = 0; line < lines; ++line) {
        const double middle = top + line + 0.5;
        if (middle >= c[0].y && middle < c[2].y) {
          // The same for the triangle on the other side of an edge, so that no
          // sample between two is left out.
          const auto crossing = [&](const Corner &from, double slope) {
            const double x =
                std::clamp(from.x + slope * (middle - from.y) - 0.5, 0.0,
                           static_cast<double>(_width));
            const int before = static_cast<int>(x);
            return before + (before < x ? 1 : 0);
          };
          const int one = crossing(c[0], each.slopes[0]);
          const int other = middle < c[1].y ? crossing(c[0], each.slopes[1])
                                            : crossing(c[1], each.slopes[2]);
          begins[line] = std::min(one, other);
          ends[line] = std::max(one, other);
        }
        if (begins[line] < ends[line]) {
          begin = std::min(begin, begins[line]);
          end = std::max(end, ends[line]);
        }
        allBegin = std::max(allBegin, begins[line]);
        allEnd = std::min(allEnd, ends[line]);
      }
      if (begin >= end)
        continue;
      const int wholeBegin = (allBegin + kTile - 1) / kTile;
      const int wholeEnd = allEnd == _width ? _tilesAcross : allEnd / kTile;
      const float start = each.base + each.down * static_cast<float>(top);
      const float nearest = std::max(0.0f, each.across * (kTile - 1)) +
                            std::max(0.0f, each.down * (kTile - 1));
      const float furthest = std::min(0.0f, each.across * (kTile - 1)) +
                             std::min(0.0f, each.down * (kTile - 1));
      for (int tile = begin / kTile; tile <= (end - 1) / kTile; ++tile) {
        const int left = tile * kTile;
        const float here = start + each.across * static_cast<float>(left);
        if (tile >= wholeBegin && tile < wholeEnd) {
          tiles[tile] = std::max(tiles[tile], here + furthest);
          continue;
        }
        if (tiles[tile] >= here + nearest)
          continue;
        if (!hasSamples[tile]) {
          hasSamples[tile] = 1;
          samples[tile].setConstant(kFar);
        }
        for (int line = 0; line < lines; ++line) {
          const int first = std::max(begins[line] - left, 0);
          const int last = std::min(ends[line] - left, kTile);
          if (first >= last)
            continue;
          auto its = samples[tile].col(line);
          its = its.max((here + each.down * static_cast<float>(line) +
                         each.across * steps)
                            .min(from[first])
                            .min(upTo[last]));
        }
      }
    }
    std::erase_if(open, [&](uint32_t at) {
      return _triangles[at].corners[2].y <= top + lines + 0.5;
    });
    for (int tile = 0; tile < _tilesAcross; ++tile) {
      if (hasSamples[tile])
        tiles[tile] = std::max(
            tiles[tile],
            samples[tile]
                .topLeftCorner(std::min(kTile, _width - tile * kTile), lines)
                .minCoeff());
      _isEmpty = _isEmpty && !(tiles[tile] > kFar);
    }
  }
  _triangles.clear();
}

bool PhViewOccluders::isBehind(const PhAABB &box,
                               const PhMatrix4f &transform) const {
  if (_isEmpty || !box.isValid())
    return false;
  const Eigen::Matrix4f &by = transform.toEigen();
  float left = std::numeric_limits<float>::infinity(), top = left;
  float right = -left, bottom = -left, nearest = -left;
  for (int corner = 0; corner < 8; ++corner) {
    const Eigen::Vector4f at =
        by * Eigen::Vector4f((corner & 1) ? box.max.x() : box.min.x(),
                             (corner & 2) ? box.max.y() : box.min.y(),
                             (corner & 4) ? box.max.z() : box.min.z(), 1.0f);
    // It begins before the depth does.
    if (!(at.z() >= 0.0f) || !(at.w() > 1e-6f))
      return false;
    const float over = 1.0f / at.w();
    const float x = at.x() * over, y = at.y() * over;
    left = std::min(left, x);
    right = std::max(right, x);
    top = std::min(top, -y);
    bottom = std::max(bottom, -y);
    nearest = std::max(nearest, _hasPerspective ? over : -at.z() * over);
  }
  // With a sample more all round: an edge may go through one.
  const auto tile = [](float at, int size, float more, int tiles) {
    const float sample = (at * 0.5f + 0.5f) * static_cast<float>(size) + more;
    return static_cast<int>(
        std::clamp(sample / kTile, 0.0f, static_cast<float>(tiles - 1)));
  };
  // None of it is in the picture: that is for others to say.
  if (!(right >= -1.0f) || !(left <= 1.0f) || !(bottom >= -1.0f) ||
      !(top <= 1.0f))
    return false;
  const int x0 = tile(left, _width, -1.0f, _tilesAcross);
  const int x1 = tile(right, _width, 1.0f, _tilesAcross);
  const int y0 = tile(top, _height, -1.0f, _tilesDown);
  const int y1 = tile(bottom, _height, 1.0f, _tilesDown);
  // What lies on a wall is not behind it.
  const float limit = nearest + 1e-5f * std::abs(nearest) + 1e-9f;
  for (int y = y0; y <= y1; ++y) {
    const float *const row =
        _tiles.data() + static_cast<size_t>(y) * _tilesAcross;
    for (int x = x0; x <= x1; ++x)
      if (!(row[x] > limit))
        return false;
  }
  return true;
}