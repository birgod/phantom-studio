#include "core/PhMeshParts.hpp"
#include "core/PhMeshRebuild.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <unordered_map>
#include <utility>
#include <vector>

#include <Eigen/Dense>

using namespace PhMeshParts;
using Eigen::Vector2f;
using Eigen::Vector3f;

namespace {

constexpr float kDegree = std::numbers::pi_v<float> / 180.0f;

uint32_t nextOf(uint32_t corner) {
  return corner % 3 == 2 ? corner - 2 : corner + 1;
}
uint32_t previousOf(uint32_t corner) {
  return corner % 3 == 0 ? corner + 2 : corner - 1;
}

// Numbers that go together.
struct Sets {
  std::vector<uint32_t> of;
  explicit Sets(size_t count) : of(count) {
    for (uint32_t i = 0; i < count; ++i)
      of[i] = i;
  }
  uint32_t operator[](uint32_t i) {
    while (of[i] != i)
      i = of[i] = of[of[i]];
    return i;
  }
  void join(uint32_t a, uint32_t b) { of[(*this)[a]] = (*this)[b]; }
};

Vector3f unit(const Vector3f &way) {
  const float length = way.norm();
  return length > 1e-20f ? Vector3f(way / length) : Vector3f(Vector3f::Zero());
}

enum class Kind : uint8_t { Within, Cut, Rim };

// What a face has at one of its points: between two edges that are cut, or are
// the end of the mesh.
struct Sector {
  uint32_t point = 0;
  uint32_t face = 0;
  int ends = 0;
  std::array<Vector3f, 2> in;    // from the edge into the face
  std::array<Vector3f, 2> along; // the edge, away from the point
  std::array<bool, 2> isCut{};
  Vector3f way = Vector3f::Zero(); // it goes this far for a width of 1
  Vector3f normal = Vector3f::Zero();
  Vector3f at = Vector3f::Zero();
  PhColor color;
};

struct Link {
  uint32_t from = 0, to = 0; // sectors
  float bend = 0.0f;
  Vector3f control = Vector3f::Zero();
};

struct Spot {
  Vector3f at, normal;
};

class Beveller {
public:
  Beveller(const PhMeshRebuild::Mesh &mesh, const PhMeshRebuild::Bevel &how)
      : _how(how), _soup(soupOf(*mesh)), _points(pointsOf(_soup.vertices)),
        _faces(0), _steps(std::clamp(how.steps, 1, 32)) {
    dropEmpty(_soup, _points);
    _edges = edgesOf(_soup.indices, _points.of);
  }

  // How many edges are cut.
  int find();
  Mesh made();

private:
  uint32_t pointAt(uint32_t corner) const {
    return _points.of[_soup.indices[corner]];
  }
  const Vector3f &placeOf(uint32_t corner) const {
    return _points.at[pointAt(corner)];
  }
  // As its corners go round, whichever way that is.
  const Vector3f &turnOf(uint32_t corner) const { return _turns[corner / 3]; }

  void findSectors();
  void findWidths();
  void keepApart();
  void keepUnfolded();
  bool isFolded(uint32_t triangle) const;
  void place();
  void findLinks();
  std::vector<Spot> arcOf(const Link &link) const;
  void moveFaces();
  void layFlat(uint32_t face, const std::vector<uint32_t> &rim);
  void addStrips();
  void addCap(const std::vector<Link> &loop);
  uint32_t add(const Spot &spot, const PhColor &color, const Vector2f &uv);

  PhMeshRebuild::Bevel _how;
  Soup _soup;
  Points _points;
  Edges _edges;
  Sets _faces; // by triangle
  int _steps;
  std::vector<Kind> _kinds;  // by edge
  std::vector<float> _bends; // by edge
  std::vector<Vector3f> _turns;
  std::vector<float> _areas;
  std::vector<uint32_t> _sectorOf; // by corner
  std::vector<Sector> _sectors;
  std::vector<bool> _isFlat;               // by face
  std::vector<uint32_t> _slotOf;           // by triangle
  std::vector<float> _widths;              // by point
  std::vector<std::array<Link, 2>> _links; // by edge: at its start and end
  std::vector<std::vector<Link>> _loops;

  std::vector<Vertex> _vertices;
  std::vector<uint32_t> _indices;
  std::vector<PhMesh3d::PhSubMesh3d> _ranges;
  float _winding = 1.0f;
};

int Beveller::find() {
  const auto triangles = static_cast<uint32_t>(_soup.indices.size() / 3);
  _winding = windingOf(_soup);
  _turns.resize(triangles);
  _areas.resize(triangles);
  for (uint32_t t = 0; t < triangles; ++t) {
    const Vector3f a = placeOf(t * 3);
    const Vector3f cross =
        (placeOf(t * 3 + 1) - a).cross(placeOf(t * 3 + 2) - a);
    _areas[t] = cross.norm();
    _turns[t] = unit(cross);
  }
  _slotOf.resize(triangles);
  for (const auto &range : _soup.ranges)
    for (uint32_t i = 0; i < range.indexCount; i += 3)
      _slotOf[(range.firstIndex + i) / 3] = range.materialSlotIndex;

  int cut = 0;
  const float over = std::max(_how.over, 0.1f) * kDegree;
  _kinds.assign(_edges.all.size(), Kind::Rim);
  _bends.assign(_edges.all.size(), 0.0f);
  _faces = Sets(triangles);
  for (size_t e = 0; e < _edges.all.size(); ++e) {
    const Edge &edge = _edges.all[e];
    // One that goes the same way in both has them face opposite ways.
    if (edge.faces != 2 || pointAt(edge.corners[0]) == pointAt(edge.corners[1]))
      continue;
    const Vector3f &a = turnOf(edge.corners[0]), &b = turnOf(edge.corners[1]);
    _bends[e] = std::atan2(a.cross(b).norm(), a.dot(b));
    if (_bends[e] > 179.0f * kDegree)
      continue;
    _kinds[e] = _bends[e] > over ? Kind::Cut : Kind::Within;
    if (_kinds[e] == Kind::Cut)
      ++cut;
    else
      _faces.join(edge.corners[0] / 3, edge.corners[1] / 3);
  }
  return cut;
}

void Beveller::findSectors() {
  const auto corners = static_cast<uint32_t>(_soup.indices.size());
  Sets same(corners);
  for (size_t e = 0; e < _edges.all.size(); ++e)
    if (_kinds[e] == Kind::Within) {
      const auto &[a, b] = _edges.all[e].corners;
      same.join(a, nextOf(b));
      same.join(nextOf(a), b);
    }
  std::vector<uint32_t> numberOf(corners, kNone);
  _sectorOf.resize(corners);
  for (uint32_t c = 0; c < corners; ++c) {
    uint32_t &number = numberOf[same[c]];
    if (number == kNone) {
      number = static_cast<uint32_t>(_sectors.size());
      _sectors.push_back({.point = pointAt(c), .face = _faces[c / 3]});
      _sectors.back().color = _soup.vertices[_soup.indices[c]].color;
    }
    _sectorOf[c] = number;
    Sector &sector = _sectors[number];
    const Vector3f here = placeOf(c);
    const Vector3f to = unit(placeOf(nextOf(c)) - here),
                   from = unit(placeOf(previousOf(c)) - here);
    // As much as it has of the corner: what is cut in two counts no more.
    sector.normal += turnOf(c) * std::acos(std::clamp(to.dot(from), -1.f, 1.f));
    const auto end = [&](uint32_t edge, const Vector3f &along,
                         const Vector3f &round) {
      if (_kinds[edge] == Kind::Within)
        return;
      if (sector.ends < 2) {
        sector.in[sector.ends] = unit(turnOf(c).cross(round));
        sector.along[sector.ends] = along;
        sector.isCut[sector.ends] = _kinds[edge] == Kind::Cut;
      }
      ++sector.ends;
    };
    end(_edges.from[c], to, to);
    end(_edges.from[previousOf(c)], from, -from);
  }
  for (Sector &sector : _sectors) {
    sector.normal = unit(sector.normal);
    if (sector.ends != 2)
      continue;
    if (sector.isCut[0] && sector.isCut[1]) {
      // As far from the one as from the other. Around the end of an edge that
      // goes no further, that is nowhere, and it comes to a point.
      const float both = 1.0f + sector.in[0].dot(sector.in[1]);
      if (both > 2e-3f)
        sector.way = (sector.in[0] + sector.in[1]) / both;
    } else if (sector.isCut[0] || sector.isCut[1]) {
      // Along the end of the mesh, which stays where it is.
      const int rim = sector.isCut[0] ? 1 : 0;
      const float apart = sector.along[rim].dot(sector.in[1 - rim]);
      if (apart > 0.05f)
        sector.way = sector.along[rim] / apart;
    }
  }

  // Whether what is within a face can be laid anew: flat, and of one material.
  const size_t triangles = _turns.size();
  std::vector<Vector3f> ways(triangles, Vector3f::Zero());
  for (uint32_t t = 0; t < triangles; ++t)
    ways[_faces[t]] += _turns[t] * _areas[t];
  _isFlat.assign(triangles, true);
  for (uint32_t t = 0; t < triangles; ++t) {
    const uint32_t face = _faces[t];
    if (_areas[t] > 0.0f && (_turns[t].dot(unit(ways[face])) < 0.99999f ||
                             _slotOf[t] != _slotOf[face]))
      _isFlat[face] = false;
  }
}

void Beveller::findWidths() {
  const size_t count = _points.at.size();
  _widths.assign(count, std::max(_how.width, 0.0f));
  if (_how.much.size() == _soup.vertices.size()) {
    std::vector<float> sum(count, 0.0f);
    std::vector<int> many(count, 0);
    for (size_t v = 0; v < _soup.vertices.size(); ++v) {
      sum[_points.of[v]] += std::clamp(_how.much[v], 0.0f, 1.0f);
      ++many[_points.of[v]];
    }
    for (size_t p = 0; p < count; ++p)
      _widths[p] *= many[p] ? sum[p] / static_cast<float>(many[p]) : 1.0f;
  }
  keepApart();
  place();
  keepUnfolded();
}

// No wider than the face has room for: what is cut off it from one side ends
// where that from another does.
void Beveller::keepApart() {
  struct Side {
    uint32_t face;
    float from, to;  // along the axis the face is longest in
    uint32_t a, b;   // points
    uint32_t sector; // of the first
  };
  std::vector<Side> sides;
  const auto corners = static_cast<uint32_t>(_soup.indices.size());
  for (uint32_t c = 0; c < corners; ++c)
    if (_kinds[_edges.from[c]] != Kind::Within)
      sides.push_back({_faces[c / 3], 0.0f, 0.0f, pointAt(c),
                       pointAt(nextOf(c)), _sectorOf[c]});
  std::ranges::stable_sort(sides, {}, &Side::face);
  struct Rim {
    size_t first = 0, last = 0;
    int axis = 0;
    float longest = 0.0f; // side, along the axis
    float fastest = 0.0f; // sector
  };
  std::vector<Rim> rims(_turns.size());
  for (size_t first = 0, last; first < sides.size(); first = last) {
    Vector3f low = _points.at[sides[first].a], high = low;
    float fastest = 0.0f;
    for (last = first;
         last < sides.size() && sides[last].face == sides[first].face; ++last) {
      low = low.cwiseMin(_points.at[sides[last].a]);
      high = high.cwiseMax(_points.at[sides[last].a]);
      fastest = std::max(fastest, _sectors[sides[last].sector].way.norm());
    }
    Rim &rim = rims[sides[first].face];
    rim = {first, last, 0, 0.0f, fastest};
    (high - low).maxCoeff(&rim.axis);
    for (size_t i = first; i < last; ++i) {
      Side &side = sides[i];
      const float a = _points.at[side.a][rim.axis],
                  b = _points.at[side.b][rim.axis];
      side.from = std::min(a, b);
      side.to = std::max(a, b);
      rim.longest = std::max(rim.longest, side.to - side.from);
    }
    std::sort(sides.begin() + static_cast<ptrdiff_t>(first),
              sides.begin() + static_cast<ptrdiff_t>(last),
              [](const Side &a, const Side &b) { return a.from < b.from; });
  }

  for (const Sector &sector : _sectors) {
    const float length = sector.way.norm();
    float &width = _widths[sector.point];
    if (length == 0.0f || !(width > 0.0f))
      continue;
    const Vector3f here = _points.at[sector.point];
    const auto limit = [&](float most) {
      width = std::clamp(most * 0.995f, 0.0f, width);
    };
    const auto keep = [&](const Vector3f &other) {
      if ((here + sector.way * width - other).norm() >= width * 0.9999f)
        return;
      // Where it is as far from that as it is wide.
      const Vector3f way = other - here;
      const float a = length * length - 1.0f, b = way.dot(sector.way),
                  c = way.squaredNorm();
      const float under = std::max(b * b - a * c, 0.0f);
      limit(a > 1e-4f ? (b - std::sqrt(under)) / a
                      : c / std::max(2.0f * b, 1e-20f));
    };
    const Rim &rim = rims[sector.face];
    const float reach = width * (length + std::max(rim.fastest, 1.0f));
    const auto last = sides.begin() + static_cast<ptrdiff_t>(rim.last);
    auto side = std::lower_bound(
        sides.begin() + static_cast<ptrdiff_t>(rim.first), last,
        here[rim.axis] - reach - rim.longest,
        [](const Side &one, float from) { return one.from < from; });
    for (; side != last && side->from <= here[rim.axis] + reach; ++side) {
      const Vector3f a = _points.at[side->a], b = _points.at[side->b];
      if (side->a != sector.point) {
        keep(a);
        // Its end goes too: no further than to where the two meet.
        const Vector3f way = a - here;
        const float nearer = (sector.way - _sectors[side->sector].way).dot(way);
        if (nearer * width >= way.squaredNorm())
          limit(way.squaredNorm() / nearer);
      }
      if (side->b != sector.point)
        keep(b);
      if (side->a == sector.point || side->b == sector.point)
        continue;
      const auto nearest = [&](const Vector3f &to) {
        const Vector3f along = b - a;
        const float t = (to - a).dot(along) / along.squaredNorm();
        return Vector3f(a + along * std::clamp(t, 0.0f, 1.0f));
      };
      keep(nearest(here));
      for (int i = 0; i < 3; ++i)
        keep(nearest(here + sector.way * width));
    }
  }
}

void Beveller::place() {
  for (Sector &sector : _sectors)
    sector.at = _points.at[sector.point] + sector.way * _widths[sector.point];
}

bool Beveller::isFolded(uint32_t triangle) const {
  const auto at = [&](uint32_t k) -> const Vector3f & {
    return _sectors[_sectorOf[triangle * 3 + k]].at;
  };
  const Vector3f cross = (at(1) - at(0)).cross(at(2) - at(0));
  return cross.dot(_turns[triangle]) < _areas[triangle] * 1e-3f;
}

// Within a face that is not flat the triangles stay as they are, so none may
// be turned over.
void Beveller::keepUnfolded() {
  const auto triangles = static_cast<uint32_t>(_turns.size());
  std::vector<uint32_t> checked;
  for (uint32_t t = 0; t < triangles; ++t)
    if (!_isFlat[_faces[t]] && _areas[t] > 0.0f)
      checked.push_back(t);
  for (int round = 0; round < 24; ++round) {
    bool isRight = true;
    for (const uint32_t t : checked) {
      if (!isFolded(t))
        continue;
      isRight = false;
      for (uint32_t k = 0; k < 3; ++k)
        if (!_sectors[_sectorOf[t * 3 + k]].way.isZero())
          _widths[pointAt(t * 3 + k)] *= round < 20 ? 0.8f : 0.0f;
    }
    if (isRight)
      return;
    place();
  }
}

// What is cut off, from face to face around each point.
void Beveller::findLinks() {
  _links.resize(_edges.all.size());
  std::vector<std::vector<std::pair<uint32_t, int>>> at(_points.at.size());
  for (uint32_t e = 0; e < _edges.all.size(); ++e) {
    if (_kinds[e] != Kind::Cut)
      continue;
    const auto &[a, b] = _edges.all[e].corners;
    _links[e][0] = {_sectorOf[nextOf(b)], _sectorOf[a], _bends[e]};
    _links[e][1] = {_sectorOf[nextOf(a)], _sectorOf[b], _bends[e]};
    at[pointAt(a)].emplace_back(e, 0);
    at[pointAt(b)].emplace_back(e, 1);
    // On the edge, where the ways across meet. Where an inner edge ends at it
    // they set out from two places: by the one further in, or what is cut off
    // this edge and off the next would run together there.
    const Vector3f here[] = {placeOf(a), placeOf(b)};
    const float length = (here[1] - here[0]).norm();
    float middle[2], most[2];
    for (int end = 0; end < 2; ++end) {
      const Vector3f along = unit(here[1 - end] - here[end]);
      const float from =
          (_sectors[_links[e][end].from].at - here[end]).dot(along);
      const float to = (_sectors[_links[e][end].to].at - here[end]).dot(along);
      middle[end] = (from + to) * 0.5f;
      most[end] = std::max(from, to);
    }
    // But not past one another.
    const float room = length * 0.9f - middle[0] - middle[1];
    const float asked = most[0] - middle[0] + most[1] - middle[1];
    const float share =
        asked > room ? std::max(room, 0.0f) / std::max(asked, 1e-20f) : 1.0f;
    for (int end = 0; end < 2; ++end)
      _links[e][end].control =
          here[end] + unit(here[1 - end] - here[end]) *
                          std::lerp(middle[end], most[end], share);
  }
  for (uint32_t p = 0; p < at.size(); ++p) {
    auto &links = at[p];
    if (links.empty())
      continue;
    const auto linkOf = [&](size_t i) -> Link & {
      return _links[links[i].first][links[i].second];
    };
    std::vector<bool> isDone(links.size());
    const auto follow = [&](size_t first) {
      std::vector<size_t> chain;
      for (size_t i = first; i < links.size();) {
        isDone[i] = true;
        chain.push_back(i);
        const uint32_t to = linkOf(i).to;
        for (i = 0; i < links.size(); ++i)
          if (!isDone[i] && linkOf(i).from == to)
            break;
      }
      const bool isClosed = linkOf(chain.back()).to == linkOf(first).from;
      if (chain.size() + (isClosed ? 0 : 1) >= 3) {
        std::vector<Link> loop;
        for (const size_t i : chain)
          loop.push_back(linkOf(i));
        if (_widths[p] > 0.0f)
          _loops.push_back(std::move(loop));
        return;
      }
      // Two edges that go on into one another have one end between them.
      float bend = 0.0f;
      for (const size_t i : chain)
        bend += linkOf(i).bend / static_cast<float>(chain.size());
      for (const size_t i : chain) {
        linkOf(i).bend = bend;
        linkOf(i).control = _points.at[p];
      }
    };
    for (size_t i = 0; i < links.size(); ++i) {
      bool isFirst = !isDone[i];
      for (size_t k = 0; k < links.size() && isFirst; ++k)
        isFirst = linkOf(k).to != linkOf(i).from;
      if (isFirst)
        follow(i);
    }
    for (size_t i = 0; i < links.size(); ++i)
      if (!isDone[i])
        follow(i);
  }
}

// Part of a circle, or where it meets the next at an angle, of an ellipse.
std::vector<Spot> Beveller::arcOf(const Link &link) const {
  const Sector &a = _sectors[link.from], &b = _sectors[link.to];
  const float half = link.bend * 0.5f;
  const float turn = std::acos(std::clamp(a.normal.dot(b.normal), -1.f, 1.f));
  std::vector<Spot> spots;
  for (int i = 0; i <= _steps; ++i) {
    if (i == 0 || i == _steps) {
      const Sector &end = i == 0 ? a : b;
      spots.push_back({end.at, end.normal});
      continue;
    }
    const float t = static_cast<float>(i) / static_cast<float>(_steps);
    const float to = std::sin(t * half), from = std::sin((1.0f - t) * half);
    const float u = to / (to + from);
    const float wa = (1 - u) * (1 - u), wb = u * u,
                wc = 2 * u * (1 - u) * std::cos(half);
    const Vector3f normal =
        a.normal * std::sin((1.0f - t) * turn) + b.normal * std::sin(t * turn);
    spots.push_back(
        {(a.at * wa + link.control * wc + b.at * wb) / (wa + wb + wc),
         turn > 1e-3f ? unit(normal) : a.normal});
  }
  return spots;
}

uint32_t Beveller::add(const Spot &spot, const PhColor &color,
                       const Vector2f &uv) {
  _vertices.push_back({PhVector3f(spot.at),
                       PhVector3f(Vector3f(spot.normal * _winding)), color,
                       PhVector2f(uv.x(), uv.y())});
  return static_cast<uint32_t>(_vertices.size() - 1);
}

void Beveller::moveFaces() {
  const auto corners = static_cast<uint32_t>(_soup.indices.size());
  // A vertex, by what it was and the sector it is in.
  Pairs held(corners);
  const auto many = static_cast<uint32_t>(_soup.vertices.size());
  struct Moved {
    uint32_t sector;
    Vector2f uv = Vector2f::Zero();
    float weight = 0.0f;
  };
  std::vector<Moved> moved;
  std::vector<uint32_t> indexOf(corners);
  for (uint32_t c = 0; c < corners; ++c) {
    bool added = false;
    uint32_t &index = held.at(_soup.indices[c], many + _sectorOf[c], added);
    if (added) {
      index = static_cast<uint32_t>(_vertices.size());
      _vertices.push_back(_soup.vertices[_soup.indices[c]]);
      moved.push_back({_sectorOf[c]});
    }
    indexOf[c] = index;
    // The picture stays where it was on the face.
    const uint32_t t = c / 3 * 3;
    if (!(_areas[c / 3] > 0.0f))
      continue;
    Eigen::Matrix<float, 3, 2> sides;
    sides << placeOf(t + 1) - placeOf(t), placeOf(t + 2) - placeOf(t);
    const auto uvAt = [&](uint32_t k) {
      const PhVector2f &uv = _soup.vertices[_soup.indices[t + k]].texCoord;
      return Vector2f(uv.x(), uv.y());
    };
    const Sector &sector = _sectors[_sectorOf[c]];
    const Vector3f away = sector.at - _points.at[sector.point];
    const Vector2f part =
        (sides.transpose() * sides).inverse() * (sides.transpose() * away);
    if (!part.allFinite())
      continue;
    moved[index].uv +=
        ((uvAt(1) - uvAt(0)) * part.x() + (uvAt(2) - uvAt(0)) * part.y()) *
        _areas[c / 3];
    moved[index].weight += _areas[c / 3];
  }
  // The normals as they were, unless they went over an edge that is cut.
  std::vector<Vector3f> normals(_sectors.size(), Vector3f::Zero());
  const auto isOwn = [&](size_t v) {
    return Vector3f(_vertices[v].normal * _winding)
               .dot(_sectors[moved[v].sector].normal) > 0.9f;
  };
  for (size_t v = 0; v < moved.size(); ++v)
    if (isOwn(v))
      normals[moved[v].sector] += Vector3f(_vertices[v].normal * _winding);
  for (size_t v = 0; v < moved.size(); ++v) {
    const Sector &sector = _sectors[moved[v].sector];
    if (sector.ends == 0)
      continue;
    Vertex &vertex = _vertices[v];
    vertex.position = PhVector3f(sector.at);
    if (!isOwn(v))
      vertex.normal = PhVector3f(Vector3f(sector.normal * _winding));
    if (moved[v].weight > 0.0f) {
      const Vector2f by = moved[v].uv / moved[v].weight;
      vertex.texCoord = vertex.texCoord + PhVector2f(by.x(), by.y());
    }
  }
  for (size_t s = 0; s < _sectors.size(); ++s)
    if (normals[s].squaredNorm() > 1e-6f)
      _sectors[s].normal = unit(normals[s]);

  // A flat face whose triangles would lie over one another is laid anew.
  const auto triangles = static_cast<uint32_t>(_turns.size());
  std::vector<bool> isNew(triangles, false);
  for (uint32_t t = 0; t < triangles; ++t)
    if (_isFlat[_faces[t]] && _areas[t] > 0.0f && isFolded(t))
      isNew[_faces[t]] = true;
  std::unordered_map<uint32_t, std::vector<uint32_t>> rims;
  for (uint32_t c = 0; c < corners; ++c)
    if (isNew[_faces[c / 3]] && _kinds[_edges.from[c]] != Kind::Within)
      rims[_faces[c / 3]].push_back(c);
  _soup.indices = std::move(indexOf);
  for (const auto &range : _soup.ranges) {
    const auto first = static_cast<uint32_t>(_indices.size());
    for (uint32_t i = range.firstIndex; i < range.firstIndex + range.indexCount;
         i += 3)
      if (!isNew[_faces[i / 3]])
        for (uint32_t k = 0; k < 3; ++k)
          _indices.push_back(_soup.indices[i + k]);
    _ranges.push_back({first, static_cast<uint32_t>(_indices.size()) - first, 0,
                       range.materialSlotIndex});
  }
  for (uint32_t t = 0; t < triangles; ++t)
    if (const auto rim = rims.find(t); rim != rims.end())
      layFlat(t, rim->second);
}

void Beveller::layFlat(uint32_t face, const std::vector<uint32_t> &rim) {
  std::vector<Segment> segments;
  std::vector<uint32_t> vertexOf;                // by place
  std::unordered_map<uint32_t, uint32_t> number; // by sector
  std::vector<Vector3f> at;
  const auto put = [&](uint32_t corner) {
    const uint32_t sector = _sectorOf[corner];
    const auto [held, added] =
        number.try_emplace(sector, static_cast<uint32_t>(at.size()));
    if (added) {
      at.push_back(_sectors[sector].at);
      vertexOf.push_back(_soup.indices[corner]);
    }
    return held->second;
  };
  for (const uint32_t c : rim) {
    const uint32_t from = put(c);
    segments.emplace_back(from, put(nextOf(c)));
  }
  int left = 0;
  const auto rings = ringsOf(segments, left);
  const std::vector<uint32_t> triangles = filled(rings, at, _turns[face]);
  const auto first = static_cast<uint32_t>(_indices.size());
  for (const uint32_t point : triangles) {
    // One where rings cross: as its neighbour nearest to it.
    while (vertexOf.size() <= point) {
      const Vector3f &place = at[vertexOf.size()];
      size_t best = 0;
      for (size_t i = 1; i < number.size(); ++i)
        if ((at[i] - place).squaredNorm() < (at[best] - place).squaredNorm())
          best = i;
      Vertex vertex = _vertices[vertexOf[best]];
      vertex.position = PhVector3f(place);
      vertexOf.push_back(static_cast<uint32_t>(_vertices.size()));
      _vertices.push_back(vertex);
    }
    _indices.push_back(vertexOf[point]);
  }
  _ranges.push_back({first, static_cast<uint32_t>(_indices.size()) - first, 0,
                     _slotOf[face]});
}

void Beveller::addStrips() {
  for (uint32_t e = 0; e < _edges.all.size(); ++e) {
    if (_kinds[e] != Kind::Cut)
      continue;
    const auto &[a, b] = _edges.all[e].corners;
    if (_widths[pointAt(a)] <= 0.0f && _widths[pointAt(b)] <= 0.0f)
      continue;
    // Both from the face that has the edge from its start to its end.
    std::vector<Spot> start = arcOf(_links[e][0]), end = arcOf(_links[e][1]);
    std::ranges::reverse(start);
    const float length = (placeOf(b) - placeOf(a)).norm();
    const PhColor colorA = _sectors[_sectorOf[a]].color,
                  colorB = _sectors[_sectorOf[b]].color;
    if (_steps == 1) {
      // Flat, with an edge on either side.
      const Vector3f cross =
          (start[1].at - start[0].at).cross(end[0].at - start[0].at) +
          (end[1].at - end[0].at).cross(end[1].at - start[1].at);
      const Vector3f normal = cross.squaredNorm() > 1e-30f
                                  ? unit(cross)
                                  : unit(start[0].normal + start[1].normal +
                                         end[0].normal + end[1].normal);
      for (Spot *spot : {&start[0], &start[1], &end[0], &end[1]})
        spot->normal = normal;
    }
    float across = 0.0f;
    std::array<uint32_t, 2> last{};
    for (int i = 0; i <= _steps; ++i) {
      if (i > 0)
        across += ((start[i].at - start[i - 1].at).norm() +
                   (end[i].at - end[i - 1].at).norm()) *
                  0.5f;
      const std::array<uint32_t, 2> row{
          add(start[i], colorA, Vector2f(0.0f, -across)),
          add(end[i], colorB, Vector2f(length, -across))};
      if (i > 0)
        _indices.insert(_indices.end(),
                        {last[1], last[0], row[0], last[1], row[0], row[1]});
      last = row;
    }
  }
}

// Where three or more of them meet: part of a ball, if they lie on one.
void Beveller::addCap(const std::vector<Link> &loop) {
  std::vector<Spot> ring;
  const PhColor color = _sectors[loop.front().from].color;
  for (const Link &link : loop) {
    const std::vector<Spot> arc = arcOf(link);
    ring.insert(ring.end(), arc.begin(), arc.end() - 1);
  }
  if (loop.back().to != loop.front().from) {
    const Sector &last = _sectors[loop.back().to];
    ring.push_back({last.at, last.normal});
  }
  Spot middle{Vector3f::Zero(), Vector3f::Zero()};
  Vector3f turn = Vector3f::Zero();
  for (size_t i = 0; i < ring.size(); ++i) {
    middle.at += ring[i].at / static_cast<float>(ring.size());
    middle.normal += ring[i].normal;
    turn += (ring[i].at - ring[0].at)
                .cross(ring[(i + 1) % ring.size()].at - ring[0].at);
  }
  middle.normal = unit(middle.normal);
  const Vector3f here = _points.at[_sectors[loop.front().from].point];
  const auto put = [&](const Spot &spot) {
    return add(spot, color,
               Vector2f((spot.at - here).x(), -(spot.at - here).y()));
  };
  const auto many = static_cast<uint32_t>(ring.size());
  if (_steps == 1) {
    const Vector3f normal =
        turn.squaredNorm() > 1e-30f ? unit(turn) : middle.normal;
    const auto first = static_cast<uint32_t>(_vertices.size());
    for (Spot spot : ring) {
      spot.normal = normal;
      put(spot);
    }
    if (many == 3) {
      _indices.insert(_indices.end(), {first, first + 1, first + 2});
      return;
    }
    const uint32_t centre = put({middle.at, normal});
    for (uint32_t i = 0; i < many; ++i)
      _indices.insert(_indices.end(),
                      {first + i, first + (i + 1) % many, centre});
    return;
  }

  // The place the faces are as far from, along their normals.
  Eigen::Matrix3f sum = Eigen::Matrix3f::Zero();
  Vector3f toward = Vector3f::Zero();
  std::vector<uint32_t> sectors;
  for (const Link &link : loop)
    sectors.push_back(link.from);
  sectors.push_back(loop.back().to);
  for (const uint32_t s : sectors) {
    const Vector3f &n = _sectors[s].normal;
    const Eigen::Matrix3f flat =
        Eigen::Matrix3f::Identity() - n * n.transpose();
    sum += flat;
    toward += flat * (_sectors[s].at - here);
  }
  const Vector3f centre = here + sum.ldlt().solve(toward);
  float low = PhMeshRebuild::kNowhere, high = 0.0f, mean = 0.0f;
  int outside = 0, inside = 0;
  for (const uint32_t s : sectors)
    ++((_sectors[s].at - centre).dot(_sectors[s].normal) > 0 ? outside
                                                             : inside);
  for (const Spot &spot : ring) {
    const float far = (spot.at - centre).norm();
    low = std::min(low, far);
    high = std::max(high, far);
    mean += far / static_cast<float>(many);
  }
  const bool isRound = centre.allFinite() && (outside == 0 || inside == 0) &&
                       low > 0.0f && high < low * 1.5f;
  Vector3f top = Vector3f::Zero();
  for (const Spot &spot : ring)
    top += spot.at - centre;
  top = unit(top);
  if (isRound)
    middle.at = centre + top * mean;

  // Elsewhere as high as the faces around it would have it.
  if (!isRound) {
    Vector3f raised = Vector3f::Zero();
    for (const Spot &spot : ring)
      raised += spot.normal * (spot.at - middle.at).dot(spot.normal);
    middle.at += raised / (2.0f * static_cast<float>(many));
  }
  const float side = outside > 0 ? 1.0f : -1.0f;
  if (isRound)
    middle.normal = top * side;
  const auto between = [&](const Spot &spot, float t) {
    if (isRound) {
      const Vector3f away = unit(spot.at - centre);
      const float turn = std::acos(std::clamp(away.dot(top), -1.0f, 1.0f));
      const Vector3f way = turn > 1e-3f
                               ? unit(away * std::sin((1.0f - t) * turn) +
                                      top * std::sin(t * turn))
                               : away;
      return Spot{centre + way * std::lerp((spot.at - centre).norm(), mean, t),
                  way * side};
    }
    // A curve that sets out along the one and comes in along the other.
    const Vector3f across = (middle.at - spot.at) / 3.0f;
    const Vector3f a = spot.at + across - spot.normal * across.dot(spot.normal);
    const Vector3f b =
        middle.at - across + middle.normal * across.dot(middle.normal);
    const float s = 1.0f - t;
    return Spot{spot.at * (s * s * s) + a * (3 * s * s * t) +
                    b * (3 * s * t * t) + middle.at * (t * t * t),
                unit(spot.normal * s + middle.normal * t)};
  };

  const int rows = std::max(2, (_steps * 3 + 4) / 5);
  uint32_t last = static_cast<uint32_t>(_vertices.size());
  for (const Spot &spot : ring)
    put(spot);
  for (int j = 1; j < rows; ++j) {
    const float t = static_cast<float>(j) / static_cast<float>(rows);
    const auto first = static_cast<uint32_t>(_vertices.size());
    for (const Spot &spot : ring)
      put(between(spot, t));
    for (uint32_t i = 0; i < many; ++i) {
      const uint32_t next = (i + 1) % many;
      const std::array<uint32_t, 4> at{last + i, last + next, first + next,
                                       first + i};
      const auto across = [&](size_t a, size_t b) {
        return (Vector3f(_vertices[at[a]].position) -
                Vector3f(_vertices[at[b]].position))
            .squaredNorm();
      };
      // The shorter way, or there would be slivers where the ring has a corner.
      const size_t k = across(1, 3) < across(0, 2) ? 1 : 0;
      _indices.insert(_indices.end(), {at[k], at[k + 1], at[k + 2], at[k],
                                       at[k + 2], at[(k + 3) % 4]});
    }
    last = first;
  }
  const uint32_t tip = put(middle);
  for (uint32_t i = 0; i < many; ++i)
    _indices.insert(_indices.end(), {last + i, last + (i + 1) % many, tip});
}

Mesh Beveller::made() {
  findSectors();
  findWidths();
  findLinks();
  moveFaces();
  const auto first = static_cast<uint32_t>(_indices.size());
  addStrips();
  for (const auto &loop : _loops)
    addCap(loop);
  _ranges.push_back(
      {first, static_cast<uint32_t>(_indices.size()) - first, 0, _how.slot});

  // Without what came to nothing, and the vertices only that had.
  std::vector<uint32_t> numberOf(_vertices.size(), kNone), indices;
  std::vector<Vertex> vertices;
  for (auto &range : _ranges) {
    const auto start = static_cast<uint32_t>(indices.size());
    for (uint32_t i = range.firstIndex; i < range.firstIndex + range.indexCount;
         i += 3) {
      const auto at = [&](uint32_t k) {
        return Vector3f(_vertices[_indices[i + k]].position);
      };
      if (at(0) == at(1) || at(1) == at(2) || at(2) == at(0))
        continue;
      for (uint32_t k = 0; k < 3; ++k) {
        uint32_t &number = numberOf[_indices[i + k]];
        if (number == kNone) {
          number = static_cast<uint32_t>(vertices.size());
          vertices.push_back(_vertices[_indices[i + k]]);
        }
        indices.push_back(number);
      }
    }
    range.firstIndex = start;
    range.indexCount = static_cast<uint32_t>(indices.size()) - start;
  }
  std::erase_if(_ranges, [](const auto &range) { return !range.indexCount; });
  return PhMeshRebuild::bySlot(meshOf(vertices, indices, _ranges));
}

} // namespace

namespace PhMeshRebuild {

Mesh bevel(const Mesh &mesh, const Bevel &how, int *count) {
  if (count)
    *count = 0;
  if (!mesh || !mesh->isValid() ||
      mesh->topology() != PhMesh3d::Topology::Triangles || !(how.width > 0.0f))
    return mesh;
  Beveller beveller(mesh, how);
  const int cut = beveller.find();
  if (count)
    *count = cut;
  return cut ? beveller.made() : mesh;
}

} // namespace PhMeshRebuild
