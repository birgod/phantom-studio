#include "core/PhMeshLevels.hpp"

#include "core/PhMesh3d.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <span>
#include <utility>

#include <meshoptimizer.h>

namespace {

// A level has at most this share of the triangles of the one before.
constexpr double kWorthwhile = 0.45;
constexpr size_t kFewest = 32;
constexpr int kMostSteps = 16;
// Of the longest side: coarser than that, a thing is a few pixels across.
constexpr float kCoarsest = 0.1f;

// A part is thinned out, not simplified, from where its radius is this many
// times the error, and where there are so many of them that it does not show
// which are gone.
constexpr float kSmall = 8.0f;
constexpr size_t kMany = 64;
constexpr float kLargest = 4.0f;
// And from where it is this many times the error, it is drawn as a card. With
// larger ones a tree gets brighter, as flat leaves shine all at once.
constexpr float kCard = 4.0f;
// What is thinner than this share of the error is made as thick, and the fewer
// of them kept.
constexpr float kThin = 0.7f;
constexpr float kThickest = 8.0f;
// The surface of a branch that is simplified is moved out by at most this share
// of the error.
constexpr float kSwell = 0.5f;

// A place has at most so many triangles. There are none any more once each has
// few, or there are few for each vertex they share, which cannot get coarser.
constexpr size_t kPlace = 32768;
constexpr size_t kFewInPlace = 1000;
constexpr size_t kFewAtShared = 8;

using Indices = std::vector<uint32_t>;

// How much of a picture some triangles cover, on an average of all sides:
// half of what each takes up where they are closed, as one is behind another,
// and all of it where they are a sheet.
class Cover {
public:
  // A triangle, by the cross product of two of its sides.
  void add(const PhVector3f &cross) {
    _sum = _sum + cross;
    for (size_t i = 0; i < kSides.size(); ++i)
      _across[i] += std::abs(cross.dot(sideOf(i)));
    _twice += cross.length();
  }
  float area() const { return _twice / 2.0f; }
  float value() const {
    float all = 0.0f;
    for (size_t i = 0; i < kSides.size(); ++i)
      all += _across[i] + std::abs(_sum.dot(sideOf(i)));
    return all / (4.0f * kSides.size());
  }
  // Whether it is a sheet, and which way that looks.
  bool isSheet() const { return _sum.length() > 0.5f * _twice; }
  PhVector3f front() const { return _sum.normalized(); }

private:
  static constexpr float kEven = 0.57735027f;
  static constexpr std::array<std::array<float, 3>, 7> kSides{
      {{1.0f, 0.0f, 0.0f},
       {0.0f, 1.0f, 0.0f},
       {0.0f, 0.0f, 1.0f},
       {kEven, kEven, kEven},
       {-kEven, kEven, kEven},
       {kEven, -kEven, kEven},
       {kEven, kEven, -kEven}}};
  static PhVector3f sideOf(size_t i) {
    return {kSides[i][0], kSides[i][1], kSides[i][2]};
  }

  PhVector3f _sum = PhVector3f::Zero();
  std::array<float, 7> _across{};
  float _twice = 0.0f;
};

// Few triangles in the place of a small part: a diamond for a leaf, and a long
// tetrahedron, which can be seen from all sides, for a twig.
struct Card {
  bool isSheet = false;
  // The vertices it has all from but where they are.
  std::array<uint32_t, 4> corners{};
  std::array<PhVector3f, 4> places;
  // From end to end, and half its width there or in the middle.
  PhVector3f from, to, middle, wide, deep;

  size_t indexCount() const { return isSheet ? 6 : 12; }
  static constexpr std::array<uint8_t, 12> kTriangles{0, 1, 2, 0, 3, 1,
                                                      0, 2, 3, 1, 3, 2};
  static constexpr std::array<uint8_t, 6> kDiamond{0, 2, 1, 0, 1, 3};
  uint32_t at(size_t i) const { return isSheet ? kDiamond[i] : kTriangles[i]; }

  void place(const PhVector3f &center, float longer, float wider) {
    const auto out = [&](const PhVector3f &point) {
      return center + (point - center) * longer;
    };
    if (isSheet)
      places = {out(from), out(to), out(middle) + wide * wider,
                out(middle) - wide * wider};
    else
      places = {out(from) + wide * wider, out(from) - wide * wider,
                out(to) + deep * wider, out(to) - deep * wider};
  }
  float cover() const {
    Cover cover;
    for (size_t i = 0; i < indexCount(); i += 3)
      cover.add((places[at(i + 1)] - places[at(i)])
                    .cross(places[at(i + 2)] - places[at(i)]));
    return cover.value();
  }
};

// What hangs together, wherever its normals or texture coordinates are cut.
struct Part {
  PhVector3f center = PhVector3f::Zero();
  float radius = 0.0f;
  float cover = 0.0f;
  bool isSheet = false;
  PhVector3f front = PhVector3f::Zero(); // of a sheet
  // It is left out once the share that is kept falls below this.
  float rank = 0.0f;
  bool isInPlaces = false; // more than one
  bool isThinned = false;
  bool isGone = false;
  // Once it is thinned: its triangles by range, and how they were simplified.
  std::vector<std::pair<uint32_t, Indices>> pieces;
  float simplifiedTo = 0.0f;
  float leftCover = 0.0f;
  // While it is not: how far its surface is moved out.
  float out = 0.0f;
  float scale = 1.0f;
  std::unique_ptr<Card> card;

  // As wide as a stick is that covers as much.
  float width() const { return cover * 0.64f / radius; }
  bool isSlender() const { return width() < 0.4f * radius; }
};

class Leveller {
public:
  explicit Leveller(const PhMesh3d &mesh)
      : _mesh(mesh), _vertices(mesh.vertices()) {
    takeTriangles(mesh);
    if (_triangles < 2 * kFewest)
      return;
    findParts();
    weighAttributes();
    if (_triangles >= PhPlacedMeshTriangles)
      findPlaces();
  }

  std::vector<PhMeshLevel> make(const std::function<bool()> &isWanted) {
    std::vector<PhMeshLevel> levels;
    size_t before = _parts.empty() ? 0 : _triangles;
    if (_places > 1)
      levels.push_back({sorted(), 0.0f, regions()});
    // Where a triangle's own size begins to matter.
    float error = 0.15f * _edge;
    for (int step = 0; step < kMostSteps && before > kFewest && error > 0.0f &&
                       error < kCoarsest * _extent;
         ++step, error *= 2.0f) {
      if (isWanted && !isWanted())
        return {};
      if (isHeldByPlaces())
        forgetPlaces();
      simplifyTo(error);
      if (count() > before * kWorthwhile && isHeldByPlaces()) {
        forgetPlaces();
        simplifyTo(error);
      }
      const size_t now = count();
      if (now == 0)
        break;
      if (now > before * kWorthwhile)
        continue;
      // What is thinner than the error is gone, though it may show that many
      // of them are: from where they are thinner still.
      auto mesh = gathered();
      const float covered = std::min(covers() / _cover, 1.0f);
      if (covered < 0.05f)
        break;
      // One that lost more and is finer has no use.
      const float off = error / (covered * covered);
      while (!levels.empty() && levels.back().error >= off)
        levels.pop_back();
      levels.push_back({std::move(mesh), off, regions()});
      before = now;
    }
    if (levels.size() == 1 && levels.front().error == 0.0f)
      levels.clear();
    return levels;
  }

private:
  const float *positions() const { return &_vertices[0].position.x(); }

  void takeTriangles(const PhMesh3d &mesh) {
    Indices all;
    if (mesh.indexCount() > 0) {
      const auto *data =
          reinterpret_cast<const uint32_t *>(mesh.indexData().data());
      all.assign(data, data + mesh.indexCount());
    } else {
      all.resize(_vertices.size());
      std::iota(all.begin(), all.end(), 0u);
    }
    std::vector<PhMesh3d::PhSubMesh3d> ranges = mesh.subMeshes();
    _isSplit = !ranges.empty();
    if (ranges.empty())
      ranges.push_back({0, static_cast<uint32_t>(all.size()), 0, 0});
    for (const auto &range : ranges) {
      _slots.push_back(range.materialSlotIndex);
      Indices &own = _solid.emplace_back();
      const size_t end = std::min<size_t>(
          size_t(range.firstIndex) + range.indexCount, all.size());
      for (size_t i = range.firstIndex; i + 2 < end; i += 3) {
        const uint32_t corners[3] = {all[i] + range.vertexOffset,
                                     all[i + 1] + range.vertexOffset,
                                     all[i + 2] + range.vertexOffset};
        if (std::ranges::all_of(corners, [&](uint32_t corner) {
              return corner < _vertices.size();
            }))
          own.insert(own.end(), corners, corners + 3);
      }
      _triangles += own.size() / 3;
    }
  }

  void addTo(Cover &cover, const Indices &indices) const {
    for (size_t i = 0; i + 2 < indices.size(); i += 3)
      cover.add(crossOf(&indices[i]));
  }

  // The way a point is moved out: not at all where two places meet.
  PhVector3f outAt(uint32_t vertex) const {
    return _border.empty() || !_border[vertex] ? _outward[vertex]
                                               : PhVector3f::Zero();
  }

  // Of each part that is not thinned out, with its surface so far out.
  template <typename Out> std::vector<Cover> solidCovers(Out &&outOf) const {
    std::vector<Cover> covers(_parts.size());
    const auto place = [&](uint32_t vertex, float out) {
      return _vertices[vertex].position + outAt(vertex) * out;
    };
    for (const Indices &indices : _solid)
      for (size_t i = 0; i + 2 < indices.size(); i += 3) {
        const uint32_t part = _partOf[indices[i]];
        const float out = outOf(part);
        const PhVector3f a = place(indices[i], out);
        covers[part].add((place(indices[i + 1], out) - a)
                             .cross(place(indices[i + 2], out) - a));
      }
    return covers;
  }

  // Branches thinner than the error have fallen flat, or are gone: what is
  // left of a part is made as much thicker.
  void swell(float error) {
    const float most = kSwell * error;
    const auto flat = solidCovers([](uint32_t) { return 0.0f; });
    const auto swollen = solidCovers([&](uint32_t) { return most; });
    for (size_t i = 0; i < _parts.size(); ++i) {
      Part &part = _parts[i];
      part.out = 0.0f;
      const float now = flat[i].value();
      const float more = swollen[i].value() - now;
      if (!part.isThinned && part.isSlender() && more > 0.0f)
        part.out = most * std::clamp((part.cover - now) / more, 0.0f, 1.0f);
    }
  }

  // What is left now, all parts one by one.
  float covers() const {
    const auto solid =
        solidCovers([&](uint32_t part) { return _parts[part].out; });
    float all = 0.0f;
    for (size_t i = 0; i < _parts.size(); ++i) {
      const Part &part = _parts[i];
      if (part.isGone)
        continue;
      all += !part.isThinned ? solid[i].value()
             : part.card     ? part.card->cover()
                             : part.leftCover * part.scale * part.scale;
    }
    return all;
  }

  PhVector3f crossOf(const uint32_t *corners) const {
    const PhVector3f &a = _vertices[corners[0]].position;
    return (_vertices[corners[1]].position - a)
        .cross(_vertices[corners[2]].position - a);
  }

  void findParts() {
    std::vector<uint32_t> &point = _point;
    point.resize(_vertices.size());
    meshopt_generatePositionRemap(point.data(), positions(), _vertices.size(),
                                  sizeof(PhMesh3d::Vertex));
    std::vector<uint32_t> up(_vertices.size());
    std::iota(up.begin(), up.end(), 0u);
    const auto rootOf = [&](uint32_t at) {
      while (up[at] != at)
        at = up[at] = up[up[at]];
      return at;
    };
    constexpr uint32_t kNone = ~0u;
    std::vector<uint32_t> usedBy(_vertices.size(), kNone);
    _lock.assign(_vertices.size(), 0);
    for (uint32_t range = 0; range < _solid.size(); ++range)
      for (size_t i = 0; i < _solid[range].size(); i += 3) {
        const uint32_t *corners = &_solid[range][i];
        const uint32_t root = rootOf(point[corners[0]]);
        up[rootOf(point[corners[1]])] = root;
        up[rootOf(point[corners[2]])] = root;
        // Where two sub-meshes meet they stay together.
        for (int k = 0; k < 3; ++k) {
          uint32_t &by = usedBy[point[corners[k]]];
          if (by == kNone)
            by = range;
          else if (by != range)
            _lock[point[corners[k]]] = meshopt_SimplifyVertex_Lock;
        }
      }
    // Which way is out, the same for all that are at one point.
    _outward.assign(_vertices.size(), PhVector3f::Zero());
    for (size_t i = 0; i < _vertices.size(); ++i)
      _outward[point[i]] = _outward[point[i]] + _vertices[i].normal;
    for (size_t i = 0; i < _vertices.size(); ++i)
      if (point[i] == i && _outward[i].length() > 1e-6f)
        _outward[i] = _outward[i].normalized();
    for (size_t i = 0; i < _vertices.size(); ++i)
      _outward[i] = _outward[point[i]];
    // A picture that is cut there stays cut there.
    for (size_t i = 0; i < _vertices.size(); ++i)
      if (point[i] != i &&
          _vertices[i].texCoord != _vertices[point[i]].texCoord)
        _lock[point[i]] |= meshopt_SimplifyVertex_Protect;
    for (size_t i = 0; i < _vertices.size(); ++i)
      _lock[i] = _lock[point[i]];

    _partOf.assign(_vertices.size(), kNone);
    std::vector<uint32_t> partAt(_vertices.size(), kNone);
    std::vector<PhAABB> bounds;
    std::vector<Cover> covers;
    for (const Indices &indices : _solid)
      for (size_t i = 0; i < indices.size(); ++i) {
        uint32_t &part = partAt[rootOf(point[indices[i]])];
        if (part == kNone) {
          part = static_cast<uint32_t>(_parts.size());
          _parts.emplace_back();
          bounds.emplace_back();
          covers.emplace_back();
        }
        _partOf[indices[i]] = part;
        bounds[part].expand(_vertices[indices[i]].position);
        if (i % 3 == 0)
          covers[part].add(crossOf(&indices[i]));
      }

    _firstOf.assign(_parts.size() + 1, 0);
    for (uint32_t part : _partOf)
      if (part != kNone)
        ++_firstOf[part + 1];
    std::partial_sum(_firstOf.begin(), _firstOf.end(), _firstOf.begin());
    _verticesOf.resize(_firstOf.back());
    Indices next(_firstOf.begin(), _firstOf.end() - 1);
    for (uint32_t i = 0; i < _partOf.size(); ++i)
      if (_partOf[i] != kNone)
        _verticesOf[next[_partOf[i]]++] = i;

    PhAABB whole;
    std::vector<PhVector3f> centers;
    for (size_t i = 0; i < _parts.size(); ++i) {
      _parts[i].center = (bounds[i].min + bounds[i].max) * 0.5f;
      _parts[i].radius = (bounds[i].max - bounds[i].min).length() * 0.5f;
      centers.push_back(_parts[i].center);
      _parts[i].cover = covers[i].value();
      _parts[i].isSheet = covers[i].isSheet();
      _parts[i].front = covers[i].front();
      _area += covers[i].area();
      _cover += _parts[i].cover;
      whole.expand(bounds[i].min);
      whole.expand(bounds[i].max);
    }
    const PhVector3f size = whole.max - whole.min;
    _extent = std::max({size.x(), size.y(), size.z()});
    _edge = std::sqrt(2.0f * _area / static_cast<float>(_triangles));

    // In the order of where they are, and each bit of that backwards: whatever
    // the share that is kept, it is as much of every place, and all of a
    // smaller one is in a larger one.
    std::vector<uint32_t> order(_parts.size());
    meshopt_spatialSortRemap(order.data(), &centers[0].x(), centers.size(),
                             sizeof(PhVector3f));
    for (size_t i = 0; i < _parts.size(); ++i) {
      uint32_t bits = order[i];
      bits = (bits >> 16) | (bits << 16);
      bits = ((bits & 0xff00ff00u) >> 8) | ((bits & 0x00ff00ffu) << 8);
      bits = ((bits & 0xf0f0f0f0u) >> 4) | ((bits & 0x0f0f0f0fu) << 4);
      bits = ((bits & 0xccccccccu) >> 2) | ((bits & 0x33333333u) << 2);
      bits = ((bits & 0xaaaaaaaau) >> 1) | ((bits & 0x55555555u) << 1);
      _parts[i].rank = static_cast<float>(bits * 0x1p-32);
    }
  }

  // Halves it, and those again, until each has few enough triangles. What is
  // small is in one place, and what the others share stays where it is.
  void findPlaces() {
    std::vector<uint32_t> trianglesOf(_parts.size(), 0);
    for (const Indices &indices : _solid)
      for (size_t i = 0; i < indices.size(); i += 3)
        ++trianglesOf[_partOf[indices[i]]];
    struct Triangle {
      PhVector3f at;
      uint32_t range, first;
    };
    std::vector<Triangle> all;
    all.reserve(_triangles);
    for (uint32_t range = 0; range < _solid.size(); ++range)
      for (uint32_t i = 0; i < _solid[range].size(); i += 3) {
        const uint32_t *corners = &_solid[range][i];
        const uint32_t at = _partOf[corners[0]];
        const Part &part = _parts[at];
        const bool isSmall =
            trianglesOf[at] < kPlace / 4 && part.radius < 0.1f * _extent;
        all.push_back({isSmall ? part.center
                               : (_vertices[corners[0]].position +
                                  _vertices[corners[1]].position +
                                  _vertices[corners[2]].position) *
                                     (1.0f / 3.0f),
                       range, i});
      }

    std::vector<std::pair<size_t, size_t>> ends; // of a place in `all`
    std::vector<std::pair<size_t, size_t>> open{{0, all.size()}};
    std::vector<float> along;
    while (!open.empty()) {
      const auto [from, to] = open.back();
      open.pop_back();
      const std::span some = std::span(all).subspan(from, to - from);
      size_t middle = 0;
      if (some.size() > kPlace) {
        PhAABB box;
        for (const Triangle &each : some)
          box.expand(each.at);
        const PhVector3f size = box.max - box.min;
        const int axis = size.x() >= size.y() && size.x() >= size.z() ? 0
                         : size.y() >= size.z()                       ? 1
                                                                      : 2;
        along.clear();
        for (const Triangle &each : some)
          along.push_back(each.at(axis));
        std::ranges::nth_element(along, along.begin() + along.size() / 2);
        const float half = along[along.size() / 2];
        // In the order they were: those that follow each other are near.
        middle = std::ranges::stable_partition(
                     some,
                     [&](const Triangle &each) { return each.at(axis) < half; })
                     .begin() -
                 some.begin();
      }
      if (middle == 0) {
        ends.emplace_back(from, to);
        continue;
      }
      open.emplace_back(from + middle, to);
      open.emplace_back(from, from + middle);
    }
    if (ends.size() < 2)
      return;

    _places = static_cast<uint32_t>(ends.size());
    std::vector<Indices> ranges(_solid.size() * _places);
    constexpr uint32_t kNone = ~0u;
    std::vector<uint32_t> usedBy(_vertices.size(), kNone);
    std::vector<uint32_t> placeOf(_parts.size(), kNone);
    _border.assign(_vertices.size(), 0);
    for (uint32_t place = 0; place < _places; ++place)
      for (size_t i = ends[place].first; i < ends[place].second; ++i) {
        const uint32_t *corners = &_solid[all[i].range][all[i].first];
        Indices &own = ranges[all[i].range * _places + place];
        own.insert(own.end(), corners, corners + 3);
        const uint32_t part = _partOf[corners[0]];
        if (placeOf[part] == kNone)
          placeOf[part] = place;
        else if (placeOf[part] != place)
          _parts[part].isInPlaces = true;
        for (int k = 0; k < 3; ++k) {
          uint32_t &by = usedBy[_point[corners[k]]];
          if (by == kNone)
            by = place;
          else if (by != place && !_border[_point[corners[k]]]) {
            _border[_point[corners[k]]] = 1;
            ++_shared;
          }
        }
      }
    for (size_t i = 0; i < _vertices.size(); ++i)
      _border[i] = _border[_point[i]];
    _ownLock = _lock;
    for (size_t i = 0; i < _vertices.size(); ++i)
      if (_border[i])
        _lock[i] = meshopt_SimplifyVertex_Lock;
    _solid = std::move(ranges);
  }

  bool isHeldByPlaces() const {
    return _places > 1 &&
           count() < std::max(_places * kFewInPlace, _shared * kFewAtShared);
  }

  void forgetPlaces() {
    std::vector<Indices> ranges(_solid.size() / _places);
    for (size_t i = 0; i < _solid.size(); ++i)
      ranges[i / _places].insert(ranges[i / _places].end(), _solid[i].begin(),
                                 _solid[i].end());
    _solid = std::move(ranges);
    for (Part &part : _parts) {
      part.isInPlaces = false;
      for (auto &piece : part.pieces)
        piece.first /= _places;
    }
    _lock = std::move(_ownLock);
    _border.clear();
    _places = 1;
  }

  // How far a point is off by as much as a normal, or a texture coordinate, is.
  void weighAttributes() {
    double surface = 0.0, picture = 0.0;
    for (const Indices &indices : _solid)
      for (size_t i = 0; i < indices.size(); i += 3) {
        surface += crossOf(&indices[i]).length();
        const PhVector2f &a = _vertices[indices[i]].texCoord;
        const PhVector2f b = _vertices[indices[i + 1]].texCoord - a;
        const PhVector2f c = _vertices[indices[i + 2]].texCoord - a;
        picture += std::abs(b.x() * c.y() - b.y() * c.x());
      }
    const float across =
        picture > 0.0 ? static_cast<float>(std::sqrt(surface / picture)) : 0.0f;
    // As they lie in a vertex: normal, colour, texture coordinate.
    const float normal = 0.5f * _edge;
    _weights = {normal, normal, normal, normal, normal,
                normal, normal, across, across};
  }

  void simplify(Indices &indices, float error, unsigned options) const {
    if (indices.empty())
      return;
    PhAABB box;
    for (uint32_t index : indices)
      box.expand(_vertices[index].position);
    const PhVector3f size = box.max - box.min;
    const float extent = std::max({size.x(), size.y(), size.z()});
    if (extent <= 0.0f)
      return;
    // They count by that extent.
    std::array<float, 9> weights = _weights;
    for (float &weight : weights)
      weight /= extent;
    const size_t left = meshopt_simplifyWithAttributes(
        indices.data(), indices.data(), indices.size(), positions(),
        _vertices.size(), sizeof(PhMesh3d::Vertex), &_vertices[0].normal.x(),
        sizeof(PhMesh3d::Vertex), weights.data(), weights.size(), _lock.data(),
        0, error,
        options | meshopt_SimplifySparse | meshopt_SimplifyErrorAbsolute |
            meshopt_SimplifyPermissive);
    indices.resize(left);
  }

  void simplifyTo(float error) {
    size_t tiny = 0;
    for (const Part &part : _parts)
      tiny += part.radius < kSmall * error;
    if (tiny >= kMany)
      setApart(error);

    // Each step begins at the one before, whose errors come to as much again.
    for (Indices &indices : _solid)
      simplify(indices, error * 0.5f, _places > 1 ? 0 : meshopt_SimplifyPrune);
    swell(error);

    for (Part &part : _parts) {
      if (!part.isThinned || part.isGone)
        continue;
      const float larger = std::min(1.0f + error / part.radius, kLargest);
      const float thicker =
          std::clamp(kThin * error / (part.width() * larger), 1.0f, kThickest);
      const float share = 1.0f / (larger * larger * thicker);
      if (part.rank >= share) {
        part.isGone = true;
        part.pieces.clear();
        part.card.reset();
        continue;
      }
      if (!part.card && part.radius < kCard * error)
        makeCard(static_cast<uint32_t>(&part - _parts.data()), thicker > 1.0f);
      if (part.card) {
        // In two steps, as the ends count too.
        float wider = larger * thicker;
        part.card->place(part.center, larger, wider);
        for (int step = 0; step < 2; ++step) {
          const float now = part.card->cover();
          if (!(now > 0.0f))
            break;
          wider = std::min(wider * part.cover / (share * now),
                           2.0f * kThickest * larger);
          part.card->place(part.center, larger, wider);
        }
        continue;
      }
      if (const float to = std::min(error * 0.5f, part.radius * 0.25f);
          to > part.simplifiedTo * 1.2f) {
        part.simplifiedTo = to;
        simplifyPart(part, to);
      }
      part.scale = std::clamp(
          std::sqrt(part.cover / std::max(part.leftCover * share, 1e-20f)),
          1.0f, larger * 1.5f);
    }
  }

  // None where it has not the vertices for one, or where that has more
  // triangles and it need not be `thicker`.
  void makeCard(uint32_t at, bool thicker) {
    Part &part = _parts[at];
    size_t most = 0, indexCount = 0;
    for (size_t i = 0; i < part.pieces.size(); ++i) {
      indexCount += part.pieces[i].second.size();
      if (part.pieces[i].second.size() > part.pieces[most].second.size())
        most = i;
    }
    auto card = std::make_unique<Card>();
    card->isSheet = part.isSheet;
    if (part.pieces.empty() || (indexCount < card->indexCount() && !thicker))
      return;
    const auto used =
        std::span(_verticesOf)
            .subspan(_firstOf[at], _firstOf[at + 1] - _firstOf[at]);

    const auto placeOf = [&](uint32_t vertex) -> const PhVector3f & {
      return _vertices[vertex].position;
    };
    // Of all it has, that of which `value` is the most.
    const auto best = [&](auto &&value) {
      return *std::ranges::max_element(used, {}, value);
    };
    PhVector3f middle = PhVector3f::Zero();
    for (uint32_t vertex : used)
      middle = middle + placeOf(vertex) * (1.0f / used.size());
    const auto farFrom = [&](const PhVector3f &point) {
      return best([&](uint32_t vertex) {
        return (placeOf(vertex) - point).lengthSquared();
      });
    };
    const uint32_t from = farFrom(middle);
    const uint32_t to = farFrom(placeOf(from));
    const PhVector3f along = (placeOf(to) - placeOf(from)).normalized();
    const auto beside = [&](uint32_t vertex) {
      const PhVector3f out = placeOf(vertex) - middle;
      return out - along * out.dot(along);
    };
    PhVector3f side = PhVector3f::Zero();
    if (card->isSheet)
      side = along.cross(part.front);
    else
      side = beside(best(
          [&](uint32_t vertex) { return beside(vertex).lengthSquared(); }));
    if (!(side.length() > 1e-6f * part.radius) || from == to)
      return;
    side = side.normalized();
    const PhVector3f other = along.cross(side);
    const auto reach = [&](const PhVector3f &way) {
      float most = 0.0f;
      for (uint32_t vertex : used)
        most = std::max(most, std::abs(beside(vertex).dot(way)));
      return most;
    };
    card->from = placeOf(from);
    card->to = placeOf(to);
    card->middle = middle;
    card->wide = side * std::max(reach(side), 1e-3f * part.radius);
    if (card->isSheet) {
      card->corners = {from, to,
                       best([&](uint32_t v) { return beside(v).dot(side); }),
                       best([&](uint32_t v) { return -beside(v).dot(side); })};
    } else {
      card->deep = other * std::max(reach(other), 0.2f * reach(side));
      // With the normals of that side of it.
      const auto facing = [&](const PhVector3f &way, float end) {
        return best([&](uint32_t v) {
          return (placeOf(v) - middle).dot(along) * end > 0.0f
                     ? _vertices[v].normal.dot(way)
                     : -2.0f;
        });
      };
      card->corners = {facing(side, -1.0f), facing(-side, -1.0f),
                       facing(other, 1.0f), facing(-other, 1.0f)};
    }
    for (size_t i = 0; i < 4; ++i)
      for (size_t k = 0; k < i; ++k)
        if (card->corners[i] == card->corners[k])
          return;
    Indices indices(card->indexCount());
    for (size_t i = 0; i < indices.size(); ++i)
      indices[i] = card->corners[card->at(i)];
    const uint32_t range = part.pieces[most].first;
    part.pieces.clear();
    part.pieces.push_back({range, std::move(indices)});
    part.card = std::move(card);
  }

  // Coarser, but not so far that it is gone.
  void simplifyPart(Part &part, float error) const {
    auto pieces = part.pieces;
    Cover cover;
    for (auto &[range, indices] : pieces) {
      simplify(indices, error, 0);
      addTo(cover, indices);
    }
    if (cover.value() < part.cover * 0.5f)
      return;
    part.pieces = std::move(pieces);
    part.leftCover = cover.value();
  }

  // What has become small enough to be thinned out is no longer solid.
  void setApart(float error) {
    for (Part &part : _parts)
      if (!part.isThinned && !part.isInPlaces && part.radius < kSmall * error) {
        part.isThinned = true;
        part.leftCover = part.cover;
      }
    for (uint32_t range = 0; range < _solid.size(); ++range) {
      Indices &indices = _solid[range];
      size_t kept = 0;
      for (size_t i = 0; i < indices.size(); i += 3) {
        Part &part = _parts[_partOf[indices[i]]];
        if (!part.isThinned) {
          std::copy_n(&indices[i], 3, &indices[kept]);
          kept += 3;
          continue;
        }
        if (part.pieces.empty() || part.pieces.back().first != range)
          part.pieces.push_back({range, {}});
        Indices &own = part.pieces.back().second;
        own.insert(own.end(), &indices[i], &indices[i] + 3);
      }
      indices.resize(kept);
    }
  }

  size_t count() const {
    size_t indices = 0;
    for (const Indices &solid : _solid)
      indices += solid.size();
    for (const Part &part : _parts)
      for (const auto &piece : part.pieces)
        indices += piece.second.size();
    return indices / 3;
  }

  // Of what is gathered().
  std::vector<PhMeshRegion> regions() const {
    std::vector<PhMeshRegion> regions;
    if (_places < 2)
      return regions;
    std::vector<size_t> counts;
    for (const Indices &indices : _solid)
      counts.push_back(indices.size());
    for (const Part &part : _parts)
      for (const auto &[range, indices] : part.pieces)
        counts[range] += indices.size();
    uint32_t first = 0;
    for (uint32_t i = 0; i < counts.size(); ++i) {
      const auto count = static_cast<uint32_t>(counts[i]);
      if (count > 0)
        regions.push_back({i % _places, i / _places, first, count});
      first += count;
    }
    return regions;
  }

  void addSubMeshes(PhMesh3d &mesh, const std::vector<Indices> &ranges) const {
    uint32_t first = 0;
    for (size_t slot = 0; _isSplit && slot < _slots.size(); ++slot) {
      uint32_t count = 0;
      for (uint32_t place = 0; place < _places; ++place)
        count += static_cast<uint32_t>(ranges[slot * _places + place].size());
      mesh.addSubMesh({first, count, 0, _slots[slot]});
      first += count;
    }
  }

  // As it is, but place by place.
  std::shared_ptr<PhMesh3d> sorted() const {
    auto mesh = std::make_shared<PhMesh3d>();
    addSubMeshes(*mesh, _solid);
    Indices all;
    for (const Indices &indices : _solid)
      all.insert(all.end(), indices.begin(), indices.end());
    mesh->setVertexData({}, _mesh.vertexCount());
    mesh->setIndexData(
        PhByteArray(reinterpret_cast<const uint8_t *>(all.data()),
                    all.size() * sizeof(uint32_t)),
        static_cast<uint32_t>(all.size()));
    return mesh;
  }

  std::shared_ptr<PhMesh3d> gathered() const {
    std::vector<Indices> ranges = _solid;
    for (const Part &part : _parts)
      for (const auto &[range, indices] : part.pieces)
        ranges[range].insert(ranges[range].end(), indices.begin(),
                             indices.end());

    auto mesh = std::make_shared<PhMesh3d>();
    addSubMeshes(*mesh, ranges);
    Indices all;
    for (size_t i = 0; i < ranges.size(); ++i) {
      if (!ranges[i].empty())
        meshopt_optimizeVertexCache(ranges[i].data(), ranges[i].data(),
                                    ranges[i].size(), _vertices.size());
      all.insert(all.end(), ranges[i].begin(), ranges[i].end());
    }

    std::vector<uint32_t> placeOf(_vertices.size());
    const size_t used = meshopt_optimizeVertexFetchRemap(
        placeOf.data(), all.data(), all.size(), _vertices.size());
    std::vector<PhMesh3d::Vertex> vertices(used);
    for (size_t i = 0; i < _vertices.size(); ++i) {
      if (placeOf[i] == ~0u)
        continue;
      PhMesh3d::Vertex &vertex = vertices[placeOf[i]] = _vertices[i];
      const Part &part = _parts[_partOf[i]];
      if (part.card)
        vertex.position =
            part.card->places[std::ranges::find(part.card->corners, i) -
                              part.card->corners.begin()];
      else if (part.isThinned)
        vertex.position =
            part.center + (vertex.position - part.center) * part.scale;
      else
        vertex.position =
            vertex.position + outAt(static_cast<uint32_t>(i)) * part.out;
    }
    for (uint32_t &index : all)
      index = placeOf[index];
    mesh->setVertexData(
        PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                    vertices.size() * sizeof(PhMesh3d::Vertex)),
        static_cast<uint32_t>(vertices.size()));
    mesh->setIndexData(
        PhByteArray(reinterpret_cast<const uint8_t *>(all.data()),
                    all.size() * sizeof(uint32_t)),
        static_cast<uint32_t>(all.size()));
    if (_mesh.hasSecondTexCoords()) {
      std::vector<PhVector2f> second(used);
      for (size_t i = 0; i < _vertices.size(); ++i)
        if (placeOf[i] != ~0u)
          second[placeOf[i]] = _mesh.secondTexCoords()[i];
      mesh->setSecondTexCoords(std::move(second));
    }
    return mesh;
  }

  const PhMesh3d &_mesh;
  std::span<const PhMesh3d::Vertex> _vertices;
  bool _isSplit = false;
  std::vector<uint32_t> _slots;
  // By sub-mesh, and in each by place, what is not thinned out.
  std::vector<Indices> _solid;
  uint32_t _places = 1;
  std::vector<uint32_t> _point; // the first vertex that is where one is
  // Whether two places meet at a vertex, and _lock without those.
  std::vector<uint8_t> _border;
  size_t _shared = 0; // points
  std::vector<unsigned char> _ownLock;
  size_t _triangles = 0;
  std::vector<Part> _parts;
  std::vector<uint32_t> _partOf;
  // Those of a part are from its first to the next one's.
  Indices _firstOf;
  Indices _verticesOf;
  std::vector<unsigned char> _lock;
  std::vector<PhVector3f> _outward;
  std::array<float, 9> _weights{};
  float _extent = 0.0f;
  float _area = 0.0f;
  float _cover = 0.0f;
  float _edge = 0.0f;
};

} // namespace

std::vector<PhMeshLevel>
phMakeMeshLevels(const PhMesh3d &mesh, const std::function<bool()> &isWanted) {
  if (!mesh.isValid() || mesh.topology() != PhMesh3d::Topology::Triangles)
    return {};
  return Leveller(mesh).make(isWanted);
}
