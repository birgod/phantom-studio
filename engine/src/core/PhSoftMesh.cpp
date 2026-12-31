#include "core/PhSoftMesh.hpp"

#include "core/PhMeshParts.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <numeric>
#include <queue>
#include <unordered_map>
#include <utility>

#include <Eigen/Dense>
#include <Eigen/Geometry>

using Eigen::Vector3f;
using PhMeshParts::kNone;
using PhMeshParts::Soup;
using PhMeshParts::Vertex;

namespace {

// ── More triangles ───────────────────────────────────────────────────────────

// Its triangles cut until no edge is longer than `longest`. The two sides of an
// edge go by the same two places, so they are cut alike, and nothing opens.
// False when that takes more than `most` places.
bool refine(Soup &soup, float longest, size_t most) {
  const float limit = longest * longest;
  for (int round = 0; round < 16; ++round) {
    PhMeshParts::Pairs middles(soup.indices.size());
    const auto isLong = [&](uint32_t a, uint32_t b) {
      return (soup.vertices[a].position.toEigen() -
              soup.vertices[b].position.toEigen())
                 .squaredNorm() > limit;
    };
    const auto middle = [&](uint32_t a, uint32_t b) {
      bool isNew = false;
      uint32_t &at = middles.at(a, b, isNew);
      if (isNew) {
        at = static_cast<uint32_t>(soup.vertices.size());
        const Vertex from = soup.vertices[a], to = soup.vertices[b];
        Vertex made = from;
        made.position = PhVector3f(
            Vector3f((from.position.toEigen() + to.position.toEigen()) * 0.5f));
        const Vector3f normal = from.normal.toEigen() + to.normal.toEigen();
        if (normal.squaredNorm() > 1e-12f)
          made.normal = PhVector3f(Vector3f(normal.normalized()));
        made.color = PhColor((from.color.r + to.color.r) * 0.5f,
                             (from.color.g + to.color.g) * 0.5f,
                             (from.color.b + to.color.b) * 0.5f,
                             (from.color.a + to.color.a) * 0.5f);
        made.texCoord = (from.texCoord + to.texCoord) * 0.5f;
        soup.vertices.push_back(made);
      }
      return at;
    };
    Soup next;
    bool isCut = false;
    next.indices.reserve(soup.indices.size());
    for (const auto &range : soup.ranges) {
      const auto first = static_cast<uint32_t>(next.indices.size());
      for (uint32_t i = range.firstIndex;
           i + 2 < range.firstIndex + range.indexCount; i += 3) {
        std::array<uint32_t, 3> v{soup.indices[i], soup.indices[i + 1],
                                  soup.indices[i + 2]};
        std::array<bool, 3> cut{isLong(v[0], v[1]), isLong(v[1], v[2]),
                                isLong(v[2], v[0])};
        const int cuts = cut[0] + cut[1] + cut[2];
        const auto add = [&](uint32_t a, uint32_t b, uint32_t c) {
          next.indices.insert(next.indices.end(), {a, b, c});
        };
        if (cuts == 0) {
          add(v[0], v[1], v[2]);
          continue;
        }
        isCut = true;
        if (cuts == 3) {
          const uint32_t ab = middle(v[0], v[1]), bc = middle(v[1], v[2]),
                         ca = middle(v[2], v[0]);
          add(v[0], ab, ca);
          add(ab, v[1], bc);
          add(ca, bc, v[2]);
          add(ab, bc, ca);
          continue;
        }
        // Round to where the first edge is cut, and with two the last is not.
        while (!cut[0] || (cuts == 2 && cut[2])) {
          std::ranges::rotate(v, v.begin() + 1);
          std::ranges::rotate(cut, cut.begin() + 1);
        }
        const uint32_t ab = middle(v[0], v[1]);
        if (cuts == 1) {
          add(v[0], ab, v[2]);
          add(ab, v[1], v[2]);
          continue;
        }
        const uint32_t bc = middle(v[1], v[2]);
        add(ab, v[1], bc);
        const auto apart = [&](uint32_t a, uint32_t b) {
          return (soup.vertices[a].position.toEigen() -
                  soup.vertices[b].position.toEigen())
              .squaredNorm();
        };
        if (apart(v[0], bc) <= apart(ab, v[2])) {
          add(v[0], ab, bc);
          add(v[0], bc, v[2]);
        } else {
          add(v[0], ab, v[2]);
          add(ab, bc, v[2]);
        }
      }
      next.ranges.push_back({first,
                             static_cast<uint32_t>(next.indices.size()) - first,
                             0, range.materialSlotIndex});
    }
    if (!isCut)
      return true;
    soup.indices = std::move(next.indices);
    soup.ranges = std::move(next.ranges);
    // Two triangles have about one place, whatever its seams.
    if (soup.indices.size() / 6 > most)
      return false;
  }
  return true;
}

// With triangles small enough for about `points` places, and no more; as it
// was where it has as many.
void refineTo(Soup &soup, float longest, int points) {
  const auto most = static_cast<size_t>(points);
  if (PhMeshParts::pointsOf(soup.vertices).at.size() >= most)
    return;
  for (int attempt = 0; attempt < 24; ++attempt, longest *= 1.19f) {
    Soup finer = soup;
    if (!refine(finer, longest, most))
      continue;
    if (finer.indices.size() == soup.indices.size())
      return;
    if (PhMeshParts::pointsOf(finer.vertices).at.size() <= most) {
      soup = std::move(finer);
      return;
    }
  }
}

float areaOf(const Soup &soup) {
  double area = 0.0;
  const auto at = [&](size_t i) -> Vector3f {
    return soup.vertices[soup.indices[i]].position.toEigen();
  };
  for (size_t i = 0; i + 2 < soup.indices.size(); i += 3)
    area += 0.5 * (at(i + 1) - at(i)).cross(at(i + 2) - at(i)).norm();
  return static_cast<float>(area);
}

// ── Fewer points ─────────────────────────────────────────────────────────────

// A surface of points, its shortest edges drawn together until few are left.
struct Coarse {
  std::vector<Vector3f> at;
  std::vector<std::array<uint32_t, 3>> faces;
  std::vector<char> isGone;              // of the faces
  std::vector<std::vector<uint32_t>> on; // the faces at each point
  std::vector<uint32_t> into; // the point it was drawn into, or itself
  std::vector<uint32_t> turn; // counts what happened to a point

  Coarse(std::vector<Vector3f> places, const std::vector<uint32_t> &corners)
      : at(std::move(places)), on(at.size()), into(at.size()),
        turn(at.size(), 0) {
    std::iota(into.begin(), into.end(), 0u);
    for (size_t i = 0; i + 2 < corners.size(); i += 3) {
      const auto face = static_cast<uint32_t>(faces.size());
      faces.push_back({corners[i], corners[i + 1], corners[i + 2]});
      for (const uint32_t point : faces.back())
        on[point].push_back(face);
    }
    isGone.assign(faces.size(), 0);
  }

  uint32_t now(uint32_t point) {
    while (into[point] != point)
      point = into[point] = into[into[point]];
    return point;
  }
  // The points joined to it, and how many faces are on each of those edges.
  void around(uint32_t point,
              std::vector<std::pair<uint32_t, int>> &out) const {
    out.clear();
    for (const uint32_t face : on[point])
      for (const uint32_t other : faces[face]) {
        if (other == point)
          continue;
        const auto known =
            std::ranges::find(out, other, &std::pair<uint32_t, int>::first);
        if (known == out.end())
          out.emplace_back(other, 1);
        else
          ++known->second;
      }
  }

  struct Kind {
    bool isBorder = false;
    bool isCorner = false; // of the border, or where more than two meet
  };
  Kind kindOf(uint32_t point,
              const std::vector<std::pair<uint32_t, int>> &beside) const {
    std::vector<Vector3f> ways;
    for (const auto &[other, count] : beside) {
      if (count > 2)
        return {true, true};
      if (count == 1)
        ways.push_back((at[other] - at[point]).normalized());
    }
    if (ways.empty())
      return {};
    return {true, ways.size() != 2 || ways[0].dot(ways[1]) > -0.9f};
  }

  // `from` into `to`, at `place`; false when the surface would fold or tear.
  bool draw(uint32_t from, uint32_t to, const Vector3f &place) {
    for (const uint32_t point : {from, to})
      for (const uint32_t face : on[point]) {
        const auto &corner = faces[face];
        const bool isBetween =
            (corner[0] == from || corner[1] == from || corner[2] == from) &&
            (corner[0] == to || corner[1] == to || corner[2] == to);
        if (isBetween)
          continue;
        std::array<Vector3f, 3> was, is;
        for (int k = 0; k < 3; ++k) {
          was[k] = at[corner[k]];
          is[k] = corner[k] == from || corner[k] == to ? place : was[k];
        }
        const Vector3f before = (was[1] - was[0]).cross(was[2] - was[0]);
        const Vector3f after = (is[1] - is[0]).cross(is[2] - is[0]);
        if (after.dot(before) <= 0.2f * after.norm() * before.norm())
          return false;
        // No slivers.
        const float longest = std::max({(is[1] - is[0]).squaredNorm(),
                                        (is[2] - is[1]).squaredNorm(),
                                        (is[0] - is[2]).squaredNorm()});
        if (after.norm() < 0.05f * longest)
          return false;
      }
    for (const uint32_t face : on[from]) {
      auto &corner = faces[face];
      if (std::ranges::find(corner, to) != corner.end()) {
        isGone[face] = 1;
        for (const uint32_t other : corner)
          if (other != from)
            std::erase(on[other], face);
        continue;
      }
      std::ranges::replace(corner, from, to);
      on[to].push_back(face);
    }
    on[from].clear();
    into[from] = to;
    at[to] = place;
    ++turn[to];
    ++turn[from];
    return true;
  }

  void drawTogether(size_t most) {
    struct Edge {
      float length;
      uint32_t a, b, turnA, turnB;
      bool operator>(const Edge &other) const { return length > other.length; }
    };
    std::priority_queue<Edge, std::vector<Edge>, std::greater<>> edges;
    std::vector<std::pair<uint32_t, int>> beside, besideOther;
    size_t left = 0;
    for (uint32_t point = 0; point < at.size(); ++point) {
      left += !on[point].empty();
      around(point, beside);
      for (const auto &[other, count] : beside)
        if (point < other)
          edges.push(
              {(at[point] - at[other]).squaredNorm(), point, other, 0, 0});
    }
    while (left > most && !edges.empty()) {
      const Edge edge = edges.top();
      edges.pop();
      uint32_t from = edge.a, to = edge.b;
      if (into[from] != from || into[to] != to || turn[from] != edge.turnA ||
          turn[to] != edge.turnB)
        continue;
      around(from, beside);
      around(to, besideOther);
      const auto shared =
          std::ranges::find(beside, to, &std::pair<uint32_t, int>::first);
      if (shared == beside.end())
        continue;
      Kind kind = kindOf(from, beside), other = kindOf(to, besideOther);
      // Two borders are drawn together along one of them only, and a corner
      // stays where it is.
      if (kind.isBorder && other.isBorder && shared->second != 1)
        continue;
      if (kind.isCorner && other.isCorner)
        continue;
      if (kind.isCorner || (kind.isBorder && !other.isBorder)) {
        std::swap(from, to);
        std::swap(kind, other);
      }
      // A point joined to both must be of a face between them, or the surface
      // would come to touch itself there.
      int common = 0;
      for (const auto &[each, count] : beside)
        common += std::ranges::find(besideOther, each,
                                    &std::pair<uint32_t, int>::first) !=
                  besideOther.end();
      if (common != shared->second ||
          beside.size() + besideOther.size() > 14 + 2 * size_t(common))
        continue;
      const Vector3f place =
          other.isBorder ? at[to] : Vector3f((at[from] + at[to]) * 0.5f);
      if (!draw(from, to, place))
        continue;
      --left;
      around(to, beside);
      for (const auto &[each, count] : beside)
        edges.push({(at[to] - at[each]).squaredNorm(), to, each, turn[to],
                    turn[each]});
    }
  }
};

// How near to `place` the triangle comes, and by what shares of its corners.
float nearest(const Vector3f &place, const Vector3f &a, const Vector3f &b,
              const Vector3f &c, Vector3f &shares) {
  const Vector3f ab = b - a, ac = c - a, ap = place - a;
  const float d1 = ab.dot(ap), d2 = ac.dot(ap);
  const Vector3f bp = place - b, cp = place - c;
  const float d3 = ab.dot(bp), d4 = ac.dot(bp);
  const float d5 = ab.dot(cp), d6 = ac.dot(cp);
  const float va = d3 * d6 - d5 * d4, vb = d5 * d2 - d1 * d6,
              vc = d1 * d4 - d3 * d2;
  if (d1 <= 0.0f && d2 <= 0.0f)
    shares = {1.0f, 0.0f, 0.0f};
  else if (d3 >= 0.0f && d4 <= d3)
    shares = {0.0f, 1.0f, 0.0f};
  else if (d6 >= 0.0f && d5 <= d6)
    shares = {0.0f, 0.0f, 1.0f};
  else if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f)
    shares = {1.0f - d1 / (d1 - d3), d1 / (d1 - d3), 0.0f};
  else if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f)
    shares = {1.0f - d2 / (d2 - d6), 0.0f, d2 / (d2 - d6)};
  else if (va <= 0.0f && d4 - d3 >= 0.0f && d5 - d6 >= 0.0f) {
    const float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
    shares = {0.0f, 1.0f - w, w};
  } else {
    const float sum = va + vb + vc;
    shares = {va / sum, vb / sum, vc / sum};
  }
  return (a * shares[0] + b * shares[1] + c * shares[2] - place).squaredNorm();
}

std::vector<Vector3f> facingOf(const std::vector<Vector3f> &at,
                               const std::vector<uint32_t> &corners) {
  std::vector<Vector3f> normals(at.size(), Vector3f::Zero());
  for (size_t i = 0; i + 2 < corners.size(); i += 3) {
    const uint32_t a = corners[i], b = corners[i + 1], c = corners[i + 2];
    const Vector3f across = (at[b] - at[a]).cross(at[c] - at[a]);
    normals[a] += across;
    normals[b] += across;
    normals[c] += across;
  }
  for (Vector3f &normal : normals)
    normal = normal.squaredNorm() > 1e-30f ? Vector3f(normal.normalized())
                                           : Vector3f::UnitY();
  return normals;
}

// ── A rope ───────────────────────────────────────────────────────────────────

// Which way the line goes at each of its points.
std::vector<Vector3f> waysOf(std::span<const PhVector3f> line) {
  std::vector<Vector3f> ways(line.size(), Vector3f::UnitY());
  for (size_t i = 0; i < line.size(); ++i) {
    const Vector3f way = line[std::min(i + 1, line.size() - 1)].toEigen() -
                         line[i > 0 ? i - 1 : 0].toEigen();
    if (way.squaredNorm() > 1e-20f)
      ways[i] = way.normalized();
    else if (i > 0)
      ways[i] = ways[i - 1];
  }
  return ways;
}

// What turned the line at each of its points from how it was at rest: the first
// the shortest way, and each further one without twisting against the one
// before.
std::vector<Eigen::Quaternionf> turnsOf(const std::vector<Vector3f> &rest,
                                        const std::vector<Vector3f> &now) {
  using Eigen::Quaternionf;
  std::vector<Quaternionf> turns(rest.size(), Quaternionf::Identity());
  for (size_t i = 0; i < rest.size(); ++i) {
    const Quaternionf before = i > 0 ? turns[i - 1] : Quaternionf::Identity();
    turns[i] = (Quaternionf::FromTwoVectors(before * rest[i], now[i]) * before)
                   .normalized();
  }
  return turns;
}

} // namespace

std::shared_ptr<const PhSoftMesh> PhSoftMesh::make(const PhMesh3d &mesh,
                                                   Form form, int points) {
  if (mesh.topology() == PhMesh3d::Topology::Lines || !mesh.isValid())
    return nullptr;
  Soup soup = PhMeshParts::soupOf(mesh);
  auto places = PhMeshParts::pointsOf(soup.vertices);
  PhMeshParts::dropEmpty(soup, places);
  if (soup.indices.empty())
    return nullptr;
  for (const uint32_t index : soup.indices)
    if (!soup.vertices[index].position.toEigen().allFinite())
      return nullptr;
  // Exactly in one place, so that what is made between two of them is, too.
  for (size_t v = 0; v < soup.vertices.size(); ++v)
    soup.vertices[v].position = PhVector3f(places.at[places.of[v]]);

  auto made = std::make_shared<PhSoftMesh>();
  made->_form = form;
  made->_vertices = std::move(soup.vertices);
  made->_indices = std::move(soup.indices);
  made->_ranges = std::move(soup.ranges);
  const bool isMade = form == Form::Sheet ? made->makeSheet(std::max(points, 4))
                      : form == Form::Solid
                          ? made->makeSolid(std::max(points, 8))
                          : made->makeRope(std::max(points, 2));
  if (!isMade)
    return nullptr;
  made->_normals = made->normalsOf(made->_places);
  return made;
}

namespace {
// Its vertices without those that no triangle has, and which are in one place.
void settle(Soup &soup, std::vector<uint32_t> &placeOf,
            std::vector<PhVector3f> &places) {
  std::vector<uint32_t> to(soup.vertices.size(), kNone);
  std::vector<Vertex> kept;
  for (uint32_t &index : soup.indices) {
    if (to[index] == kNone) {
      to[index] = static_cast<uint32_t>(kept.size());
      kept.push_back(soup.vertices[index]);
    }
    index = to[index];
  }
  soup.vertices = std::move(kept);
  auto points = PhMeshParts::pointsOf(soup.vertices);
  placeOf = std::move(points.of);
  places.clear();
  for (const Vector3f &at : points.at)
    places.emplace_back(at);
}
} // namespace

bool PhSoftMesh::makeSheet(int points) {
  Soup soup{std::move(_vertices), std::move(_indices), std::move(_ranges)};
  const float area = areaOf(soup);
  _extent = area;
  if (!(area > 0.0f))
    return false;
  // As long as the edges of so many points spread evenly are.
  refineTo(soup,
           1.2f * std::sqrt(2.0f * area / (std::sqrt(3.0f) * float(points))),
           points);
  settle(soup, _placeOf, _places);
  _vertices = std::move(soup.vertices);
  _indices = std::move(soup.indices);
  _ranges = std::move(soup.ranges);

  std::vector<uint32_t> corners(_indices.size());
  for (size_t i = 0; i < corners.size(); ++i)
    corners[i] = _placeOf[_indices[i]];
  std::vector<PhVector2f> laid(_places.size(), PhVector2f::Zero());
  for (size_t v = _vertices.size(); v-- > 0;)
    laid[_placeOf[v]] = _vertices[v].texCoord;
  if (_places.size() <= static_cast<size_t>(points)) {
    _points = _places;
    _elements = std::move(corners);
    _texCoords = std::move(laid);
    return true;
  }

  std::vector<Vector3f> at;
  at.reserve(_places.size());
  for (const PhVector3f &place : _places)
    at.push_back(place.toEigen());
  Coarse coarse(at, corners);
  coarse.drawTogether(static_cast<size_t>(points));
  std::vector<uint32_t> to(at.size(), kNone);
  std::vector<Vector3f> left;
  for (size_t face = 0; face < coarse.faces.size(); ++face) {
    if (coarse.isGone[face])
      continue;
    for (const uint32_t point : coarse.faces[face]) {
      if (to[point] == kNone) {
        to[point] = static_cast<uint32_t>(left.size());
        left.push_back(coarse.at[point]);
        _texCoords.push_back(laid[point]);
      }
      _elements.push_back(to[point]);
    }
  }
  if (_elements.empty())
    return false;
  _isCoarser = true;
  for (const Vector3f &point : left)
    _points.emplace_back(point);

  // Each place on the triangle that is nearest, of those about the point it was
  // drawn into: another layer of cloth beside it is not asked.
  const auto normals = facingOf(left, _elements);
  _holds.resize(_places.size());
  std::vector<uint32_t> faces;
  for (size_t p = 0; p < _places.size(); ++p) {
    const uint32_t root = coarse.now(static_cast<uint32_t>(p));
    faces = coarse.on[root];
    for (const uint32_t face : coarse.on[root])
      for (const uint32_t point : coarse.faces[face])
        for (const uint32_t next : coarse.on[point])
          if (std::ranges::find(faces, next) == faces.end())
            faces.push_back(next);
    Hold &hold = _holds[p];
    float best = std::numeric_limits<float>::max();
    for (const uint32_t face : faces) {
      const auto &corner = coarse.faces[face];
      Vector3f shares;
      const float apart =
          nearest(at[p], coarse.at[corner[0]], coarse.at[corner[1]],
                  coarse.at[corner[2]], shares);
      if (apart >= best)
        continue;
      best = apart;
      for (int k = 0; k < 3; ++k) {
        hold.of[k] = to[corner[k]];
        hold.share[k] = shares[k];
      }
    }
    if (best == std::numeric_limits<float>::max())
      return false;
    // On the plane of that triangle, up along the normals between its corners.
    const Vector3f &a = left[hold.of[0]], &b = left[hold.of[1]],
                   &c = left[hold.of[2]];
    Eigen::Matrix3f frame;
    frame.col(0) = b - a;
    frame.col(1) = c - a;
    float up = 0.0f;
    Vector3f shares(hold.share[0], hold.share[1], hold.share[2]);
    for (int turn = 0; turn < 6; ++turn) {
      const Vector3f normal =
          (normals[hold.of[0]] * shares[0] + normals[hold.of[1]] * shares[1] +
           normals[hold.of[2]] * shares[2])
              .normalized();
      frame.col(2) = normal;
      const Vector3f solved = frame.partialPivLu().solve(at[p] - a);
      if (!solved.allFinite() || solved.head<2>().cwiseAbs().maxCoeff() > 3.0f)
        break;
      shares = {1.0f - solved[0] - solved[1], solved[0], solved[1]};
      up = solved[2];
    }
    for (int k = 0; k < 3; ++k)
      hold.share[k] = shares[k];
    hold.away = {0.0f, up, 0.0f};
  }
  return true;
}

bool PhSoftMesh::makeSolid(int points) {
  Vector3f low = Vector3f::Constant(std::numeric_limits<float>::max());
  Vector3f high = -low;
  for (const uint32_t index : _indices) {
    const Vector3f at = _vertices[index].position.toEigen();
    low = low.cwiseMin(at);
    high = high.cwiseMax(at);
  }
  const Vector3f size = high - low;
  if (!(size.maxCoeff() > 0.0f))
    return false;
  // A sheet has some depth, or there would be nothing within it.
  const Vector3f thick = size.cwiseMax(size.maxCoeff() * 0.01f);
  low -= (thick - size) * 0.5f;

  // A box of cells, those with some of it in them kept. Larger ones until there
  // are few enough points.
  Eigen::Vector3i count;
  Vector3f step;
  std::vector<char> isIn;
  std::vector<uint32_t> pointAt;
  const auto cell = [&](int x, int y, int z) {
    return (size_t(z) * count.y() + y) * count.x() + x;
  };
  const auto corner = [&](int x, int y, int z) {
    return (size_t(z) * (count.y() + 1) + y) * (count.x() + 1) + x;
  };
  size_t made = 0;
  for (float edge = std::cbrt(thick.prod() / float(points));; edge *= 1.08f) {
    for (int axis = 0; axis < 3; ++axis) {
      count[axis] = std::clamp(int(std::lround(thick[axis] / edge)), 1, 128);
      step[axis] = thick[axis] / float(count[axis]);
    }
    const bool isLast = count.maxCoeff() == 1;
    if (!isLast &&
        size_t(count.x() + 1) * size_t(count.y() + 1) * size_t(count.z() + 1) >
            size_t(points) * 64)
      continue;
    // 1: the surface goes through it. 2: outside, as far as one gets there from
    // the edge of the box.
    isIn.assign(size_t(count.x()) * count.y() * count.z(), 0);
    const float fine = step.minCoeff() * 0.45f;
    const auto cellOf = [&](const Vector3f &at) {
      Eigen::Vector3i in;
      for (int axis = 0; axis < 3; ++axis)
        in[axis] = std::clamp(int((at[axis] - low[axis]) / step[axis]), 0,
                              count[axis] - 1);
      return cell(in.x(), in.y(), in.z());
    };
    for (size_t i = 0; i + 2 < _indices.size(); i += 3) {
      const Vector3f a = _vertices[_indices[i]].position.toEigen();
      const Vector3f ab = _vertices[_indices[i + 1]].position.toEigen() - a;
      const Vector3f ac = _vertices[_indices[i + 2]].position.toEigen() - a;
      const int parts = std::clamp(
          int(std::ceil(std::max({ab.norm(), ac.norm(), (ac - ab).norm()}) /
                        fine)),
          1, 512);
      // Within the triangle rather than on its edge, which may be the side of a
      // cell that has nothing of it.
      for (int u = 0; u < parts; ++u)
        for (int v = 0; u + v < parts; ++v)
          isIn[cellOf(a + ab * ((float(u) + 0.33f) / float(parts)) +
                      ac * ((float(v) + 0.33f) / float(parts)))] = 1;
    }
    std::vector<Eigen::Vector3i> open;
    const auto visit = [&](int x, int y, int z) {
      if (x < 0 || y < 0 || z < 0 || x >= count.x() || y >= count.y() ||
          z >= count.z() || isIn[cell(x, y, z)] != 0)
        return;
      isIn[cell(x, y, z)] = 2;
      open.emplace_back(x, y, z);
    };
    for (int z = 0; z < count.z(); ++z)
      for (int y = 0; y < count.y(); ++y)
        for (int x = 0; x < count.x(); ++x)
          if (x == 0 || y == 0 || z == 0 || x + 1 == count.x() ||
              y + 1 == count.y() || z + 1 == count.z())
            visit(x, y, z);
    while (!open.empty()) {
      const Eigen::Vector3i at = open.back();
      open.pop_back();
      visit(at.x() - 1, at.y(), at.z());
      visit(at.x() + 1, at.y(), at.z());
      visit(at.x(), at.y() - 1, at.z());
      visit(at.x(), at.y() + 1, at.z());
      visit(at.x(), at.y(), at.z() - 1);
      visit(at.x(), at.y(), at.z() + 1);
    }
    pointAt.assign(size_t(count.x() + 1) * (count.y() + 1) * (count.z() + 1),
                   kNone);
    made = 0;
    for (int z = 0; z < count.z(); ++z)
      for (int y = 0; y < count.y(); ++y)
        for (int x = 0; x < count.x(); ++x)
          if (isIn[cell(x, y, z)] != 2)
            for (int k = 0; k < 8; ++k) {
              uint32_t &point =
                  pointAt[corner(x + (k & 1), y + (k >> 1 & 1), z + (k >> 2))];
              if (point == kNone)
                point = static_cast<uint32_t>(made++);
            }
    if (isLast || made <= static_cast<size_t>(points))
      break;
  }

  // Enough triangles to show how it bends.
  Soup soup{std::move(_vertices), std::move(_indices), std::move(_ranges)};
  refineTo(soup, step.maxCoeff() * 1.45f,
           static_cast<int>(std::max<size_t>(size_t(points) * 4, 2000)));
  settle(soup, _placeOf, _places);
  _vertices = std::move(soup.vertices);
  _indices = std::move(soup.indices);
  _ranges = std::move(soup.ranges);

  std::vector<Vector3f> at(made);
  for (int z = 0; z <= count.z(); ++z)
    for (int y = 0; y <= count.y(); ++y)
      for (int x = 0; x <= count.x(); ++x)
        if (const uint32_t point = pointAt[corner(x, y, z)]; point != kNone)
          at[point] =
              low + step.cwiseProduct(Vector3f(float(x), float(y), float(z)));
  // Each cell in six, all about the diagonal from its first corner to its last:
  // the cells beside it cut the face between them the same way.
  static constexpr int kWays[6][2] = {{1, 3}, {3, 2}, {2, 6},
                                      {6, 4}, {4, 5}, {5, 1}};
  std::vector<uint32_t> firstOf(isIn.size(), kNone); // element of each cell
  for (int z = 0; z < count.z(); ++z)
    for (int y = 0; y < count.y(); ++y)
      for (int x = 0; x < count.x(); ++x) {
        if (isIn[cell(x, y, z)] == 2)
          continue;
        firstOf[cell(x, y, z)] = static_cast<uint32_t>(_elements.size() / 4);
        const auto of = [&](int k) {
          return pointAt[corner(x + (k & 1), y + (k >> 1 & 1), z + (k >> 2))];
        };
        for (const auto &way : kWays)
          _elements.insert(_elements.end(),
                           {of(0), of(way[0]), of(way[1]), of(7)});
      }

  // The corners of the cells that stick out of it, in to its surface, as far as
  // no element is squashed.
  std::vector<std::vector<uint32_t>> elementsOn(at.size());
  for (size_t i = 0; i < _elements.size(); ++i)
    elementsOn[_elements[i]].push_back(static_cast<uint32_t>(i / 4));
  const auto volumeOf = [&](uint32_t element) {
    const uint32_t *v = &_elements[size_t(element) * 4];
    return (at[v[1]] - at[v[0]])
               .cross(at[v[2]] - at[v[0]])
               .dot(at[v[3]] - at[v[0]]) /
           6.0f;
  };
  const float whole = step.prod() / 6.0f;
  std::vector<std::vector<uint32_t>> placesIn(isIn.size());
  const auto cellAt = [&](const Vector3f &place) {
    Eigen::Vector3i in;
    for (int axis = 0; axis < 3; ++axis)
      in[axis] = std::clamp(int((place[axis] - low[axis]) / step[axis]), 0,
                            count[axis] - 1);
    return in;
  };
  for (size_t p = 0; p < _places.size(); ++p) {
    const Eigen::Vector3i in = cellAt(_places[p].toEigen());
    placesIn[cell(in.x(), in.y(), in.z())].push_back(static_cast<uint32_t>(p));
  }
  for (int z = 0; z <= count.z(); ++z)
    for (int y = 0; y <= count.y(); ++y)
      for (int x = 0; x <= count.x(); ++x) {
        const uint32_t point = pointAt[corner(x, y, z)];
        if (point == kNone)
          continue;
        // On the outside, but not of the box, whose sides are the mesh's.
        bool isOuter = false;
        float best = std::numeric_limits<float>::max();
        Vector3f to = at[point];
        for (int k = 0; k < 8; ++k) {
          const int cx = x - (k & 1), cy = y - (k >> 1 & 1), cz = z - (k >> 2);
          if (cx < 0 || cy < 0 || cz < 0 || cx >= count.x() ||
              cy >= count.y() || cz >= count.z() ||
              isIn[cell(cx, cy, cz)] == 2) {
            isOuter = true;
            continue;
          }
          for (const uint32_t p : placesIn[cell(cx, cy, cz)]) {
            const Vector3f place = _places[p].toEigen();
            if (const float apart = (place - at[point]).squaredNorm();
                apart < best) {
              best = apart;
              to = place;
            }
          }
        }
        if (!isOuter || best == std::numeric_limits<float>::max())
          continue;
        const Vector3f was = at[point];
        for (const float share : {1.0f, 0.6f, 0.3f}) {
          at[point] = was + (to - was) * share;
          if (std::ranges::all_of(elementsOn[point], [&](uint32_t element) {
                return volumeOf(element) * (whole > 0.0f ? 1.0f : -1.0f) >
                       0.2f * std::abs(whole);
              }))
            break;
          at[point] = was;
        }
      }
  double volume = 0.0;
  for (size_t element = 0; element * 4 < _elements.size(); ++element)
    volume += std::abs(volumeOf(static_cast<uint32_t>(element)));
  _extent = static_cast<float>(volume);
  for (const Vector3f &point : at)
    _points.emplace_back(point);

  // Each place in the element it is in, or that is nearest to having it.
  _isCoarser = true;
  _holds.resize(_places.size());
  _texCoords.assign(_points.size(), PhVector2f::Zero());
  std::vector<float> nearestTo(_points.size(),
                               std::numeric_limits<float>::max());
  std::vector<PhVector2f> laid(_places.size(), PhVector2f::Zero());
  for (size_t v = _vertices.size(); v-- > 0;)
    laid[_placeOf[v]] = _vertices[v].texCoord;
  for (size_t p = 0; p < _places.size(); ++p) {
    const Vector3f place = _places[p].toEigen();
    const Eigen::Vector3i in = cellAt(place);
    float best = -std::numeric_limits<float>::max();
    for (int reach = 0; reach <= 1 && best < -1e-3f; ++reach)
      for (int z = in.z() - reach; z <= in.z() + reach; ++z)
        for (int y = in.y() - reach; y <= in.y() + reach; ++y)
          for (int x = in.x() - reach; x <= in.x() + reach; ++x) {
            if (x < 0 || y < 0 || z < 0 || x >= count.x() || y >= count.y() ||
                z >= count.z() || firstOf[cell(x, y, z)] == kNone)
              continue;
            for (uint32_t e = 0; e < 6; ++e) {
              const uint32_t *v =
                  &_elements[size_t(firstOf[cell(x, y, z)] + e) * 4];
              Eigen::Matrix3f frame;
              frame << at[v[1]] - at[v[0]], at[v[2]] - at[v[0]],
                  at[v[3]] - at[v[0]];
              const Vector3f solved =
                  frame.partialPivLu().solve(place - at[v[0]]);
              const float least =
                  std::min(solved.minCoeff(), 1.0f - solved.sum());
              if (!solved.allFinite() || least <= best)
                continue;
              best = least;
              _holds[p].of = {v[0], v[1], v[2], v[3]};
              _holds[p].share = {1.0f - solved.sum(), solved[0], solved[1],
                                 solved[2]};
            }
          }
    if (best == -std::numeric_limits<float>::max())
      return false;
    for (const uint32_t point : _holds[p].of)
      if (const float apart = (at[point] - place).squaredNorm();
          apart < nearestTo[point]) {
        nearestTo[point] = apart;
        _texCoords[point] = laid[p];
      }
  }
  return true;
}

bool PhSoftMesh::makeRope(int points) {
  Soup soup{std::move(_vertices), std::move(_indices), std::move(_ranges)};
  // The way it is longest.
  const auto spread = [](const Soup &soup, Vector3f &middle) {
    Eigen::Matrix3f about = Eigen::Matrix3f::Zero();
    middle.setZero();
    float weight = 0.0f;
    std::vector<std::pair<Vector3f, float>> parts;
    for (size_t i = 0; i + 2 < soup.indices.size(); i += 3) {
      const Vector3f a = soup.vertices[soup.indices[i]].position.toEigen(),
                     b = soup.vertices[soup.indices[i + 1]].position.toEigen(),
                     c = soup.vertices[soup.indices[i + 2]].position.toEigen();
      const float area = (b - a).cross(c - a).norm();
      for (const Vector3f &at : {a, b, c})
        parts.emplace_back(at, area);
      middle += (a + b + c) * area;
      weight += 3.0f * area;
    }
    if (weight > 0.0f)
      middle /= weight;
    for (const auto &[at, area] : parts)
      about += (at - middle) * (at - middle).transpose() * area;
    return about;
  };
  Vector3f middle;
  const Eigen::SelfAdjointEigenSolver<Eigen::Matrix3f> solver(
      spread(soup, middle));
  Vector3f way = solver.eigenvectors().col(2);
  if (!way.allFinite() || way.squaredNorm() < 0.5f)
    return false;
  // From its upper end, or else from the one further along an axis.
  if (std::abs(way.y()) > 0.1f ? way.y() > 0.0f : way.sum() < 0.0f)
    way = -way;
  float from = std::numeric_limits<float>::max(), to = -from;
  for (const uint32_t index : soup.indices) {
    const float along =
        way.dot(soup.vertices[index].position.toEigen() - middle);
    from = std::min(from, along);
    to = std::max(to, along);
  }
  const float length = to - from;
  if (!(length > 0.0f))
    return false;
  const auto parts = static_cast<size_t>(points - 1);
  const float part = length / float(parts);
  refineTo(soup, part * 1.01f, std::max(points * 32, 4000));
  settle(soup, _placeOf, _places);
  _vertices = std::move(soup.vertices);
  _indices = std::move(soup.indices);
  _ranges = std::move(soup.ranges);

  // The middle of what is about each point; where there is nothing, between
  // those that have some.
  std::vector<Vector3f> sum(parts + 1, Vector3f::Zero());
  std::vector<float> weight(parts + 1, 0.0f);
  std::vector<float> along(_places.size());
  for (size_t p = 0; p < _places.size(); ++p) {
    const Vector3f off = _places[p].toEigen() - middle;
    along[p] = (way.dot(off) - from) / part;
    const Vector3f across = off - way * way.dot(off);
    const auto at = std::min(static_cast<size_t>(along[p]), parts - 1);
    const float share = std::clamp(along[p] - float(at), 0.0f, 1.0f);
    sum[at] += across * (1.0f - share);
    weight[at] += 1.0f - share;
    sum[at + 1] += across * share;
    weight[at + 1] += share;
  }
  std::vector<PhVector3f> line(parts + 1);
  for (size_t i = 0; i <= parts; ++i) {
    size_t before = i, after = i;
    while (before > 0 && weight[before] < 1e-3f)
      --before;
    while (after < parts && weight[after] < 1e-3f)
      ++after;
    const auto at = [&](size_t k) -> Vector3f {
      return weight[k] < 1e-3f ? Vector3f::Zero()
                               : Vector3f(sum[k] / weight[k]);
    };
    const float share =
        after > before ? float(i - before) / float(after - before) : 0.0f;
    line[i] =
        PhVector3f(Vector3f(middle + way * (from + part * float(i)) +
                            at(before) * (1.0f - share) + at(after) * share));
  }
  _points = line;
  _extent = 0.0f;
  for (size_t i = 0; i < parts; ++i) {
    _elements.insert(_elements.end(),
                     {static_cast<uint32_t>(i), static_cast<uint32_t>(i + 1)});
    _extent += (line[i + 1] - line[i]).norm();
  }
  _isCoarser = true;
  _texCoords.assign(line.size(), PhVector2f::Zero());
  _holds.resize(_places.size());
  double thick = 0.0;
  for (size_t p = 0; p < _places.size(); ++p) {
    const auto at =
        std::min(static_cast<size_t>(std::max(along[p], 0.0f)), parts - 1);
    const float share = std::clamp(along[p] - float(at), 0.0f, 1.0f);
    Hold &hold = _holds[p];
    hold.of = {static_cast<uint32_t>(at), static_cast<uint32_t>(at + 1), 0, 0};
    hold.share = {1.0f - share, share, 0.0f, 0.0f};
    hold.away = _places[p] - (line[at] * (1.0f - share) + line[at + 1] * share);
    thick += hold.away.norm();
  }
  _radius = static_cast<float>(thick / double(_places.size()));
  for (size_t v = 0; v < _vertices.size(); ++v) {
    const Hold &hold = _holds[_placeOf[v]];
    _texCoords[hold.of[hold.share[1] > 0.5f ? 1 : 0]] = _vertices[v].texCoord;
  }
  return true;
}

std::vector<PhVector3f>
PhSoftMesh::normalsOf(std::span<const PhVector3f> places) const {
  std::vector<PhVector3f> normals(places.size(), PhVector3f::Zero());
  for (size_t i = 0; i + 2 < _indices.size(); i += 3) {
    const uint32_t a = _placeOf[_indices[i]], b = _placeOf[_indices[i + 1]],
                   c = _placeOf[_indices[i + 2]];
    const PhVector3f across =
        (places[b] - places[a]).cross(places[c] - places[a]);
    normals[a] += across;
    normals[b] += across;
    normals[c] += across;
  }
  for (PhVector3f &normal : normals) {
    const float length = normal.norm();
    normal = length > 1e-15f ? PhVector3f(normal / length) : PhVector3f::Zero();
  }
  return normals;
}

void PhSoftMesh::place(std::span<const PhVector3f> points,
                       std::vector<PhMesh3d::Vertex> &out) const {
  out = _vertices;
  if (points.size() != _points.size())
    return;
  std::vector<PhVector3f> held;
  std::span<const PhVector3f> places = points;
  if (!_holds.empty()) {
    held.resize(_holds.size());
    if (_form == Form::Sheet) {
      std::vector<Vector3f> at;
      at.reserve(points.size());
      for (const PhVector3f &point : points)
        at.push_back(point.toEigen());
      const auto normals = facingOf(at, _elements);
      for (size_t p = 0; p < held.size(); ++p) {
        const Hold &hold = _holds[p];
        Vector3f place = Vector3f::Zero(), normal = Vector3f::Zero();
        for (int k = 0; k < 3; ++k) {
          place += at[hold.of[k]] * hold.share[k];
          normal += normals[hold.of[k]] * hold.share[k];
        }
        if (normal.squaredNorm() > 1e-12f)
          place += normal.normalized() * hold.away.y();
        held[p] = PhVector3f(place);
      }
    } else if (_form == Form::Rope) {
      const auto turns = turnsOf(waysOf(_points), waysOf(points));
      for (size_t p = 0; p < held.size(); ++p) {
        const Hold &hold = _holds[p];
        const Eigen::Quaternionf turn =
            turns[hold.of[0]].slerp(hold.share[1], turns[hold.of[1]]);
        held[p] =
            PhVector3f(Vector3f(points[hold.of[0]].toEigen() * hold.share[0] +
                                points[hold.of[1]].toEigen() * hold.share[1] +
                                turn * hold.away.toEigen()));
      }
    } else {
      for (size_t p = 0; p < held.size(); ++p) {
        const Hold &hold = _holds[p];
        Vector3f place = Vector3f::Zero();
        for (int k = 0; k < 4; ++k)
          place += points[hold.of[k]].toEigen() * hold.share[k];
        held[p] = PhVector3f(place);
      }
    }
    places = held;
  }

  const auto normals = normalsOf(places);
  std::vector<Eigen::Quaternionf> turns(places.size());
  for (size_t p = 0; p < turns.size(); ++p)
    turns[p] =
        _normals[p].squaredNorm() > 0.5f && normals[p].squaredNorm() > 0.5f
            ? Eigen::Quaternionf::FromTwoVectors(_normals[p].toEigen(),
                                                 normals[p].toEigen())
            : Eigen::Quaternionf::Identity();
  for (size_t v = 0; v < out.size(); ++v) {
    const uint32_t place = _placeOf[v];
    out[v].position = places[place];
    out[v].normal =
        PhVector3f(Vector3f(turns[place] * out[v].normal.toEigen()));
  }
}

PhSoftMesh::Mesh PhSoftMesh::drawn(std::span<const PhVector3f> points) const {
  std::vector<PhMesh3d::Vertex> vertices;
  place(points, vertices);
  return PhMeshParts::meshOf(vertices, _indices, _ranges);
}
