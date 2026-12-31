#include "core/PhPieceBonds.hpp"

#include "core/PhMeshParts.hpp"
#include "core/PhSideBySide.hpp"
#include "math/PhBoxTree.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>
#include <unordered_map>
#include <utility>

#include <Eigen/Geometry>

using Eigen::Vector3f;

namespace {

struct Triangle {
  Vector3f a, b, c;
  Vector3f normal; // as long as the triangle is large, twice

  explicit Triangle(const PhVector3f *corners)
      : a(corners[0].toEigen()), b(corners[1].toEigen()),
        c(corners[2].toEigen()), normal((b - a).cross(c - a)) {}

  // Whether `at` is over it, no farther off than `within`.
  bool isUnder(const Vector3f &at, float within) const {
    const float square = normal.squaredNorm();
    const float away = (at - a).dot(normal);
    if (away * away > within * within * square)
      return false;
    const float u = (b - a).cross(at - a).dot(normal) / square;
    const float v = (at - a).cross(c - a).dot(normal) / square;
    constexpr float kEdge = -1e-3f;
    return u >= kEdge && v >= kEdge && u + v <= 1.0f - kEdge;
  }
};

// Triangles of a piece in one plane, of which what is broken has many: each cut
// went through the faces of those before it.
struct Face {
  uint32_t piece = 0;
  Vector3f normal;
  float along = 0.0f; // of the plane, from the origin
  float area = 0.0f;
  PhAABB box;
  std::vector<Triangle> triangles;

  // Whether the two look at each other, with some of each no farther off the
  // plane of the other than `within`.
  bool isFacing(const Face &other, float within) const {
    constexpr float kFacing = -0.7f;
    const float cosine = normal.dot(other.normal);
    return cosine < kFacing && comesNear(other.box, within) &&
           other.comesNear(box, within);
  }
  bool comesNear(const PhAABB &other, float within) const {
    const Vector3f middle = (other.min + other.max).toEigen() * 0.5f;
    const Vector3f half = (other.max - other.min).toEigen() * 0.5f;
    return std::abs(middle.dot(normal) - along) <=
           half.dot(normal.cwiseAbs()) + within;
  }
  bool isUnder(const Vector3f &at, float within) const {
    return std::ranges::any_of(triangles, [&](const Triangle &triangle) {
      return triangle.isUnder(at, within);
    });
  }
};

// Those of all pieces, the few near a place found without the rest.
struct Faces {
  std::vector<Face> all;
  std::vector<uint32_t> firstOf; // of each piece, and the end
  PhBoxTree tree;

  Faces(std::span<const PhPieceBonds::Piece> pieces, float within) {
    for (uint32_t piece = 0; piece < pieces.size(); ++piece) {
      firstOf.push_back(static_cast<uint32_t>(all.size()));
      const std::vector<PhVector3f> &corners = pieces[piece].corners;
      for (size_t i = 0; i + 2 < corners.size(); i += 3) {
        const Triangle triangle(&corners[i]);
        const float twice = triangle.normal.norm();
        if (!(twice > 0.0f))
          continue;
        Face &face = faceOf(piece, triangle, triangle.normal / twice, within);
        face.area += twice * 0.5f;
        for (size_t k = 0; k < 3; ++k)
          face.box.expand(corners[i + k]);
        face.triangles.push_back(triangle);
      }
    }
    firstOf.push_back(static_cast<uint32_t>(all.size()));
    std::vector<PhAABB> boxes;
    for (const Face &face : all)
      boxes.push_back(face.box);
    tree.build(boxes);
  }

  Face &faceOf(uint32_t piece, const Triangle &triangle, const Vector3f &normal,
               float within) {
    // A round or a rough one has no two alike: do not look for long.
    constexpr size_t kLook = 64;
    const size_t first = firstOf.back();
    for (size_t i = all.size(); i-- > first && all.size() - i <= kLook;) {
      Face &face = all[i];
      const auto isIn = [&](const Vector3f &corner) {
        return std::abs(corner.dot(face.normal) - face.along) <= within * 0.1f;
      };
      if (normal.dot(face.normal) > 0.999f && isIn(triangle.a) &&
          isIn(triangle.b) && isIn(triangle.c))
        return face;
    }
    Face &face = all.emplace_back();
    face.piece = piece;
    face.normal = normal;
    face.along = triangle.a.dot(normal);
    return face;
  }
};

// Which of the others the surface of a piece lies against.
std::vector<uint32_t> metBy(uint32_t piece, const Faces &faces, float within) {
  constexpr float kSamples = 128.0f; // of a whole surface
  const std::span<const Face> own(faces.all.begin() + faces.firstOf[piece],
                                  faces.all.begin() + faces.firstOf[piece + 1]);
  float area = 0.0f;
  for (const Face &face : own)
    area += face.area;
  const int least = own.size() > 100 ? 1 : 64; // of each face
  std::vector<uint32_t> met;
  std::vector<const Face *> near;
  for (const Face &face : own) {
    near.clear();
    const PhVector3f middle = (face.box.min + face.box.max) * 0.5f;
    const float reach = within + (face.box.max - middle).norm();
    faces.tree.around(middle, reach, [&](uint32_t i) {
      const Face &other = faces.all[i];
      if (other.piece != piece && face.isFacing(other, within))
        near.push_back(&other);
      return reach;
    });
    if (near.empty())
      continue;
    const int count =
        std::clamp(static_cast<int>(face.area / area * kSamples), least, 128);
    size_t of = 0;
    float before = 0.0f; // what the triangles before have of the face
    for (int i = 0; i < count; ++i) {
      const float wanted = face.area * (static_cast<float>(i) + 0.5f) /
                           static_cast<float>(count);
      const auto areaOf = [&](size_t t) {
        return face.triangles[t].normal.norm() * 0.5f;
      };
      while (of + 1 < face.triangles.size() && before + areaOf(of) < wanted)
        before += areaOf(of++);
      const Triangle &triangle = face.triangles[of];
      // Evenly over it, however many: two numbers that never fall together.
      float u = std::fmod(0.5f + 0.7548777f * static_cast<float>(i), 1.0f);
      float v = std::fmod(0.5f + 0.5698403f * static_cast<float>(i), 1.0f);
      if (u + v > 1.0f) {
        u = 1.0f - u;
        v = 1.0f - v;
      }
      if (i == 0)
        u = v = 1.0f / 3.0f;
      const Vector3f at = triangle.a + (triangle.b - triangle.a) * u +
                          (triangle.c - triangle.a) * v;
      for (const Face *other : near)
        if (!std::ranges::count(met, other->piece) &&
            other->isUnder(at, within))
          met.push_back(other->piece);
    }
  }
  return met;
}

} // namespace

PhAABB PhPieceBonds::Piece::bounds() const {
  PhAABB box;
  for (const PhVector3f &corner : corners)
    box.expand(corner);
  return box;
}

float PhPieceBonds::Piece::volume(PhVector3f &middle) const {
  const PhAABB box = bounds();
  if (!box.isValid()) {
    middle = {0.0f, 0.0f, 0.0f};
    return 0.0f;
  }
  // About a place of its own, for the sake of what stands far away.
  const Eigen::Vector3d from =
      ((box.min + box.max) * 0.5f).toEigen().cast<double>();
  Eigen::Vector3d sum = Eigen::Vector3d::Zero();
  double whole = 0.0;
  for (size_t i = 0; i + 2 < corners.size(); i += 3) {
    const Eigen::Vector3d a = corners[i].toEigen().cast<double>() - from,
                          b = corners[i + 1].toEigen().cast<double>() - from,
                          c = corners[i + 2].toEigen().cast<double>() - from;
    const double part = a.dot(b.cross(c)) / 6.0;
    whole += part;
    sum += (a + b + c) * (part * 0.25);
  }
  const Vector3f sizes = (box.max - box.min).toEigen();
  const double most = sizes.cast<double>().prod();
  // An open one comes to anything.
  if (std::abs(whole) > most * 1e-4 && std::abs(whole) <= most * 1.0001) {
    const Eigen::Vector3d at = sum / whole;
    if ((at.cwiseAbs().array() <= sizes.cast<double>().array() * 0.5 + 1e-6)
            .all()) {
      middle = PhVector3f(Vector3f((from + at).cast<float>()));
      return static_cast<float>(std::abs(whole));
    }
  }
  middle = PhVector3f(Vector3f(from.cast<float>()));
  return static_cast<float>(most);
}

float PhPieceBonds::Piece::distance(const PhVector3f &at) const {
  float best = std::numeric_limits<float>::infinity();
  for (size_t i = 0; i + 2 < corners.size(); i += 3)
    best = std::min(best, PhMeshParts::nearestOn(
                              corners[i].toEigen(), corners[i + 1].toEigen(),
                              corners[i + 2].toEigen(), at.toEigen())
                              .squared);
  return std::sqrt(best);
}

PhPieceBonds::PhPieceBonds(std::span<const Piece> pieces, float within) {
  within = std::max(within, 1e-5f);
  const Faces faces(pieces, within);
  // Asked from both sides: what is small may lie between the places that were
  // looked at on what is large.
  std::vector<std::vector<uint32_t>> met(pieces.size());
  constexpr size_t kAtOnce = 32;
  phSideBySide((pieces.size() + kAtOnce - 1) / kAtOnce, [&](size_t part) {
    const size_t end = std::min((part + 1) * kAtOnce, pieces.size());
    for (size_t piece = part * kAtOnce; piece < end; ++piece)
      met[piece] = metBy(static_cast<uint32_t>(piece), faces, within);
  });
  for (uint32_t piece = 0; piece < pieces.size(); ++piece)
    for (const uint32_t other : met[piece])
      _bonds.push_back({std::min(piece, other), std::max(piece, other)});
  const auto before = [](const Bond &a, const Bond &b) {
    return std::pair(a.one, a.two) < std::pair(b.one, b.two);
  };
  std::ranges::sort(_bonds, before);
  const auto twice = std::ranges::unique(_bonds);
  _bonds.erase(twice.begin(), twice.end());
}

bool PhPieceBonds::strike(std::span<const Blow> blows, float strength,
                          float spread) {
  spread = std::clamp(spread, 0.0f, 1.0f);
  std::unordered_map<uint32_t, std::vector<uint32_t>> bondsOf;
  for (uint32_t i = 0; i < _bonds.size(); ++i) {
    bondsOf[_bonds[i].one].push_back(i);
    bondsOf[_bonds[i].two].push_back(i);
  }
  // Those on one piece come together.
  std::map<uint32_t, float> on;
  for (const Blow &blow : blows)
    on[blow.piece] += blow.impulse;
  std::vector<float> loads(_bonds.size(), 0.0f);
  for (const auto &[piece, impulse] : on) {
    std::vector<uint32_t> front{piece};
    std::unordered_map<uint32_t, bool> isReached{{piece, true}};
    std::vector<char> isFelt(_bonds.size(), 0);
    // What is felt too faintly to matter even with others is left out.
    for (float load = impulse; load > strength * 1e-2f && !front.empty();
         load *= spread) {
      std::vector<uint32_t> next;
      for (const uint32_t at : front)
        for (const uint32_t bond : bondsOf[at]) {
          if (std::exchange(isFelt[bond], 1))
            continue;
          loads[bond] += load;
          const uint32_t other =
              _bonds[bond].one == at ? _bonds[bond].two : _bonds[bond].one;
          if (isReached.try_emplace(other, true).second)
            next.push_back(other);
        }
      front = std::move(next);
    }
  }
  size_t kept = 0;
  for (size_t i = 0; i < _bonds.size(); ++i)
    if (!(loads[i] > strength))
      _bonds[kept++] = _bonds[i];
  const bool isAny = kept < _bonds.size();
  _bonds.resize(kept);
  return isAny;
}

void PhPieceBonds::cutOff(uint32_t piece) {
  std::erase_if(_bonds, [&](const Bond &bond) {
    return bond.one == piece || bond.two == piece;
  });
}

std::vector<std::vector<uint32_t>>
PhPieceBonds::lumps(std::span<const uint32_t> pieces) const {
  std::unordered_map<uint32_t, uint32_t> at;
  for (const uint32_t piece : pieces)
    at.emplace(piece, static_cast<uint32_t>(at.size()));
  std::vector<uint32_t> above(at.size());
  std::iota(above.begin(), above.end(), 0u);
  const auto top = [&](uint32_t i) {
    while (above[i] != i)
      i = above[i] = above[above[i]];
    return i;
  };
  for (const Bond &bond : _bonds) {
    const auto one = at.find(bond.one), two = at.find(bond.two);
    if (one != at.end() && two != at.end())
      above[top(one->second)] = top(two->second);
  }
  std::vector<std::vector<uint32_t>> lumps;
  std::unordered_map<uint32_t, size_t> lumpOf;
  for (const uint32_t piece : pieces) {
    const auto [held, isNew] =
        lumpOf.try_emplace(top(at.at(piece)), lumps.size());
    if (isNew)
      lumps.emplace_back();
    lumps[held->second].push_back(piece);
  }
  return lumps;
}
