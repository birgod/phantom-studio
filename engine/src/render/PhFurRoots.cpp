#include "render/PhFurRoots.hpp"

#include "core/PhMesh3d.hpp"
#include "math/PhBoxTree.hpp"
#include "os/PhParallel.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <span>

#include <Eigen/Dense>

namespace {

using Root = PhFurRoots::Root;
using Vec = Eigen::Vector3f;

constexpr float kDegree = 3.14159265f / 180.0f;
// Strands that one row of work is.
constexpr int kRow = 256;

uint32_t hashed(uint32_t v) {
  const uint32_t state = v * 747796405u + 2891336453u;
  const uint32_t word = ((state >> ((state >> 28) + 4)) ^ state) * 277803737u;
  return (word >> 22) ^ word;
}
float partOf(uint32_t bits) { return float(bits >> 8) * (1.0f / 16777216.0f); }

uint32_t reversed(uint32_t v) {
  v = (v << 16) | (v >> 16);
  v = ((v & 0x00ff00ffu) << 8) | ((v & 0xff00ff00u) >> 8);
  v = ((v & 0x0f0f0f0fu) << 4) | ((v & 0xf0f0f0f0u) >> 4);
  v = ((v & 0x33333333u) << 2) | ((v & 0xccccccccu) >> 2);
  return ((v & 0x55555555u) << 1) | ((v & 0xaaaaaaaau) >> 1);
}
// Sobol's second number; the first is the bits the other way round.
uint32_t secondOf(uint32_t i) {
  uint32_t result = 0;
  for (uint32_t v = 1u << 31; i; i >>= 1, v ^= v >> 1)
    if (i & 1)
      result ^= v;
  return result;
}

template <typename Work> void inRows(size_t count, const Work &work) {
  phParallelRows(kRow * 64, int((count + kRow - 1) / kRow),
                 [&](int first, int last) {
                   const size_t end = std::min(size_t(last) * kRow, count);
                   for (size_t i = size_t(first) * kRow; i < end; ++i)
                     work(i);
                 });
}

// The triangles it grows on, and where one is by a share of all of it.
struct Skin {
  struct Triangle {
    std::array<uint32_t, 3> corners;
    double upTo;
  };
  std::span<const PhMesh3d::Vertex> vertices;
  std::vector<Triangle> triangles;
  double area = 0.0;

  Skin(const PhMesh3d &mesh, int slot) : vertices(mesh.vertices()) {
    if (mesh.topology() != PhMesh3d::Topology::Triangles)
      return;
    const auto *indices =
        reinterpret_cast<const uint32_t *>(mesh.indexData().data());
    const auto add = [&](uint64_t first, uint64_t count, int64_t offset) {
      const uint64_t end = std::min<uint64_t>(first + count, mesh.indexCount());
      for (uint64_t i = first; i + 3 <= end; i += 3) {
        Triangle triangle{};
        bool isWhole = true;
        for (int k = 0; k < 3; ++k) {
          const int64_t at = int64_t(indices[i + k]) + offset;
          isWhole = isWhole && at >= 0 && at < int64_t(vertices.size());
          triangle.corners[k] = uint32_t(at);
        }
        if (!isWhole)
          continue;
        const double size =
            0.5 *
            double((place(triangle.corners[1]) - place(triangle.corners[0]))
                       .cross(place(triangle.corners[2]) -
                              place(triangle.corners[0]))
                       .norm());
        if (!(size > 0.0) || !std::isfinite(size))
          continue;
        area += size;
        triangle.upTo = area;
        triangles.push_back(triangle);
      }
    };
    if (mesh.subMeshes().empty() && slot <= 0)
      add(0, mesh.indexCount(), 0);
    for (const auto &part : mesh.subMeshes())
      if (slot < 0 || int(part.materialSlotIndex) == slot)
        add(part.firstIndex, part.indexCount, part.vertexOffset);
  }

  Vec place(uint32_t vertex) const {
    return vertices[vertex].position.toEigen();
  }
  Vec placeOf(const Root &root) const {
    return blend(root, [&](uint32_t v) { return place(v); });
  }
  Vec normalOf(const Root &root) const {
    Vec normal = blend(
        root, [&](uint32_t v) -> Vec { return vertices[v].normal.toEigen(); });
    if (!(normal.squaredNorm() > 1e-12f))
      normal = (place(root.corners[1]) - place(root.corners[0]))
                   .cross(place(root.corners[2]) - place(root.corners[0]));
    return normal.normalized();
  }
  template <typename Of> Vec blend(const Root &root, const Of &of) const {
    return of(root.corners[0]) * (1.0f - root.second - root.third) +
           of(root.corners[1]) * root.second + of(root.corners[2]) * root.third;
  }

  // At two numbers from 0 to 1.
  Root rootAt(double share, float across) const {
    const double at = share * area;
    const auto found =
        std::ranges::upper_bound(triangles, at, {}, &Triangle::upTo);
    const auto triangle = found == triangles.end() ? std::prev(found) : found;
    const double from =
        triangle == triangles.begin() ? 0.0 : std::prev(triangle)->upTo;
    const float within = float(std::clamp(
        (at - from) / std::max(triangle->upTo - from, 1e-300), 0.0, 1.0));
    const float r = std::sqrt(within);
    Root root;
    root.corners = triangle->corners;
    root.second = r * (1.0f - across);
    root.third = r * across;
    lieAt(root);
    return root;
  }
  void lieAt(Root &root) const {
    PhVector2f uv(0.0f, 0.0f);
    const float shares[] = {1.0f - root.second - root.third, root.second,
                            root.third};
    for (int k = 0; k < 3; ++k)
      for (int axis = 0; axis < 2; ++axis)
        root.texCoord[axis] +=
            vertices[root.corners[k]].texCoord[axis] * shares[k];
  }
  // Has it lie along `way`, as far as the skin lets it, turned by `turn`.
  void comb(Root &root, const Vec &way, float turn) const {
    const Vec up = normalOf(root);
    Vec along = way - up * up.dot(way);
    // Straight up or down there is no way to lie.
    if (!(along.squaredNorm() > 1e-8f * way.squaredNorm()))
      along = up.unitOrthogonal();
    along = Eigen::AngleAxisf(turn, up) * along.normalized();
    // As a sum of the triangle's two sides, which bend with it.
    Eigen::Matrix<float, 3, 2> sides;
    sides.col(0) = place(root.corners[1]) - place(root.corners[0]);
    sides.col(1) = place(root.corners[2]) - place(root.corners[0]);
    // By each side's own length, for one that is much longer is as good.
    const float lengths[] = {sides.col(0).norm(), sides.col(1).norm()};
    sides.col(0) /= lengths[0];
    sides.col(1) /= lengths[1];
    const Eigen::Vector2f solved =
        (sides.transpose() * sides).inverse() * (sides.transpose() * along);
    if (solved.allFinite()) {
      root.way[0] = solved.x() / lengths[0];
      root.way[1] = solved.y() / lengths[1];
    } else {
      root.way[0] = 1.0f / lengths[0];
    }
  }
};

// Which of a few places are nearest to one, on the same side of the body.
struct Near {
  std::vector<Vec> places, normals;
  PhBoxTree tree;

  Near(const Skin &skin, std::span<const Root> roots) {
    std::vector<PhAABB> boxes;
    for (const Root &root : roots) {
      places.push_back(skin.placeOf(root));
      normals.push_back(skin.normalOf(root));
      PhAABB box;
      box.expand(PhVector3f(places.back()));
      boxes.push_back(box);
    }
    tree.build(boxes);
  }

  // Sorted, nearest first; those that are not there have no end of distance.
  template <size_t Count>
  std::array<std::pair<float, uint32_t>, Count> of(const Vec &at,
                                                   const Vec &normal) const {
    std::array<std::pair<float, uint32_t>, Count> best;
    best.fill({std::numeric_limits<float>::infinity(), 0u});
    tree.around(PhVector3f(at), best.back().first, [&](uint32_t id) {
      // One that faces away is as if it were further off, up to three times.
      const float off =
          (places[id] - at).norm() *
          (2.0f - std::clamp(normals[id].dot(normal), -1.0f, 1.0f));
      if (off < best.back().first) {
        best.back() = {off, id};
        for (size_t i = Count - 1; i > 0 && best[i].first < best[i - 1].first;
             --i)
          std::swap(best[i], best[i - 1]);
      }
      return best.back().first;
    });
    return best;
  }
};

// One that leans over, and the further up the more.
PhFurRoots::Shape leaning(float lean, float bend) {
  PhFurRoots::Shape shape;
  Eigen::Vector2f at(0.0f, 0.0f);
  constexpr int kParts = PhFurRoots::Knots - 1;
  for (int k = 0; k <= kParts; ++k) {
    shape[size_t(k)] = PhVector4f(at.x(), at.y(), 0.0f, 0.0f);
    const float up = (float(k) + 0.5f) / kParts;
    // Flat on the skin it would be in it.
    const float angle = std::clamp(lean + bend * (up - 0.5f) * 2.0f *
                                              std::min(lean + 0.5f, 1.0f),
                                   0.0f, 1.15f) *
                        85.0f * kDegree;
    at += Eigen::Vector2f(std::sin(angle), std::cos(angle)) / kParts;
  }
  return shape;
}

// The place on the skin that is nearest to one.
bool nearestOn(const Skin &skin, const PhBoxTree &tree, const Vec &to,
               Root &root) {
  float best = std::numeric_limits<float>::infinity();
  tree.around(PhVector3f(to), best, [&](uint32_t id) {
    const auto &corners = skin.triangles[id].corners;
    const Vec a = skin.place(corners[0]), b = skin.place(corners[1]) - a,
              c = skin.place(corners[2]) - a, p = to - a;
    // In the triangle's plane, and then no further than its sides.
    const float bb = b.dot(b), bc = b.dot(c), cc = c.dot(c);
    const float pb = p.dot(b), pc = p.dot(c);
    const float whole = bb * cc - bc * bc;
    float u = (cc * pb - bc * pc) / whole, v = (bb * pc - bc * pb) / whole;
    if (!(u >= 0.0f && v >= 0.0f && u + v <= 1.0f)) {
      float nearest = std::numeric_limits<float>::infinity();
      const auto side = [&](float u0, float v0, float u1, float v1) {
        const Vec from = b * u0 + c * v0, way = b * (u1 - u0) + c * (v1 - v0);
        const float t =
            std::clamp((p - from).dot(way) / way.squaredNorm(), 0.0f, 1.0f);
        const float off = (p - from - way * t).squaredNorm();
        if (off < nearest) {
          nearest = off;
          u = u0 + (u1 - u0) * t;
          v = v0 + (v1 - v0) * t;
        }
      };
      side(0, 0, 1, 0);
      side(0, 0, 0, 1);
      side(1, 0, 0, 1);
    }
    const float off = (p - b * u - c * v).norm();
    if (off < best) {
      best = off;
      root = {};
      root.corners = corners;
      root.second = u;
      root.third = v;
    }
    return best;
  });
  return std::isfinite(best);
}

// A line as a guide: where it grows, and its knots from there, as far apart
// each.
bool takeLine(const Skin &skin, const PhBoxTree &tree,
              const std::vector<PhVector3f> &line, float unit, Root &root,
              PhFurRoots::Shape &shape) {
  std::vector<Vec> points;
  std::vector<float> upTo{0.0f};
  for (const PhVector3f &point : line) {
    const Vec at = point.toEigen();
    if (!at.allFinite())
      return false;
    if (points.empty()) {
      points.push_back(at);
      continue;
    }
    const float step = (at - points.back()).norm();
    if (step > 0.0f) {
      points.push_back(at);
      upTo.push_back(upTo.back() + step);
    }
  }
  if (points.size() < 2)
    return false;

  if (!nearestOn(skin, tree, points.front(), root))
    return false;
  skin.lieAt(root);

  const Vec up = skin.normalOf(root);
  const Vec whole = points.back() - points.front();
  skin.comb(root, whole, 0.0f);
  Vec along = whole - up * up.dot(whole);
  along = along.squaredNorm() > 1e-8f * whole.squaredNorm()
              ? Vec(along.normalized())
              : up.unitOrthogonal();
  const Vec across = along.cross(up);
  const float length = upTo.back();
  size_t piece = 0;
  for (size_t k = 0; k < PhFurRoots::Knots; ++k) {
    const float at = length * float(k) / float(PhFurRoots::Knots - 1);
    while (piece + 2 < upTo.size() && upTo[piece + 1] < at)
      ++piece;
    const float t = std::clamp(
        (at - upTo[piece]) / (upTo[piece + 1] - upTo[piece]), 0.0f, 1.0f);
    const Vec off = (points[piece] + (points[piece + 1] - points[piece]) * t -
                     points.front()) /
                    length;
    shape[k] = PhVector4f(off.dot(along), off.dot(up), off.dot(across), 0.0f);
  }
  root.length = length * unit;
  return true;
}

PhBoxTree treeOf(const Skin &skin) {
  std::vector<PhAABB> boxes;
  for (const auto &triangle : skin.triangles) {
    PhAABB box;
    for (const uint32_t corner : triangle.corners)
      box.expand(skin.vertices[corner].position);
    boxes.push_back(box);
  }
  PhBoxTree tree;
  tree.build(boxes);
  return tree;
}

// One that leans as all do at the skin, and from there on hangs down `comb`,
// over the skin where that is in the way. `length` is in the mesh's units.
PhFurRoots::Shape hanging(const Skin &skin, const PhBoxTree &tree,
                          const Root &root, const PhFurRoots::Shape &leans,
                          const Vec &comb, float hang, float length) {
  // Steps between two knots.
  constexpr int kFine = 3;
  const Vec from = skin.placeOf(root), up = skin.normalOf(root);
  Vec along =
      (skin.place(root.corners[1]) - skin.place(root.corners[0])) *
          root.way[0] +
      (skin.place(root.corners[2]) - skin.place(root.corners[0])) * root.way[1];
  along = (along - up * up.dot(along)).normalized();
  const Vec across = along.cross(up);
  const float step = length / float(kFine * (PhFurRoots::Knots - 1));
  // Where it lies on the skin, others lie under it.
  const float off = 0.02f * length;
  PhFurRoots::Shape shape;
  shape[0] = PhVector4f(0.0f, 0.0f, 0.0f, 0.0f);
  Vec at = from;
  for (size_t k = 1; k < PhFurRoots::Knots; ++k) {
    const Vec lean = along * (leans[k].x() - leans[k - 1].x()) +
                     up * (leans[k].y() - leans[k - 1].y());
    for (int i = 0; i < kFine; ++i) {
      const float upTo =
          (float(k - 1) + float(i + 1) / kFine) / float(PhFurRoots::Knots - 1);
      const float falls = std::min(upTo * hang / (1.001f - hang), 1.0f);
      Vec way = lean.normalized() * (1.0f - falls) + comb * falls;
      if (!(way.squaredNorm() > 1e-8f))
        way = lean;
      const Vec before = at;
      at += way.normalized() * step;
      if (Root under; nearestOn(skin, tree, at, under)) {
        const Vec out = skin.normalOf(under), on = skin.placeOf(under);
        const float high = out.dot(at - on);
        const float least = std::min(off, 0.5f * upTo * length);
        if (high < least)
          at += out * (least - high);
      }
      // As long as it was.
      at = before + (at - before).normalized() * step;
    }
    const Vec by = (at - from) / length;
    shape[k] = PhVector4f(by.dot(along), by.dot(up), by.dot(across), 0.0f);
  }
  return shape;
}

} // namespace

std::shared_ptr<const PhFurRoots>
PhFurRoots::grow(const PhMesh3d &mesh, const Groom &groom, const Lines &lines) {
  const Skin skin(mesh, groom.materialSlot);
  if (skin.triangles.empty() || groom.count == 0)
    return nullptr;
  auto made = std::make_shared<PhFurRoots>();
  made->_area = float(skin.area) * groom.unit * groom.unit;

  const uint32_t across = hashed(groom.seed), turn = hashed(across);
  const Vec comb = groom.comb.toEigen();
  // The `i`th place on it, of however many.
  const auto rootOf = [&](size_t i) {
    return skin.rootAt(double(reversed(uint32_t(i)) ^ across) / 4294967296.0,
                       partOf(secondOf(uint32_t(i)) ^ turn));
  };

  std::vector<Root> &guides = made->_guides;
  if (!lines.empty()) {
    const PhBoxTree tree = treeOf(skin);
    for (const auto &line : lines) {
      Root root;
      Shape shape;
      if (guides.size() < MostGuides &&
          takeLine(skin, tree, line, groom.unit, root, shape)) {
        guides.push_back(root);
        made->_shapes.push_back(shape);
      }
    }
    made->_areMetres = !guides.empty();
  }
  if (guides.empty()) {
    guides.resize(std::clamp(groom.guides, 1u, MostGuides));
    inRows(guides.size(), [&](size_t i) {
      guides[i] = rootOf(i);
      skin.comb(guides[i], comb, 0.0f);
    });
    made->_shapes.assign(guides.size(), leaning(groom.lean, groom.bend));
    const float length = groom.length / groom.unit;
    if (groom.hang > 0.0f && length > 0.0f && comb.norm() > 1e-9f) {
      const PhBoxTree tree = treeOf(skin);
      const Shape leans = made->_shapes.front();
      inRows(guides.size(), [&](size_t i) {
        made->_shapes[i] =
            hanging(skin, tree, guides[i], leans, comb.normalized(),
                    std::min(groom.hang, 1.0f), length);
      });
    }
  }

  made->_isDraped = made->_areMetres || groom.hang > 0.0f;
  std::vector<Root> &strands = made->_strands;
  strands.resize(std::min(groom.count, MostStrands));
  const float spread = std::clamp(groom.combSpread, 0.0f, 180.0f) * kDegree;
  const Near guidesNear(skin, guides);
  const float reach = made->_areMetres && groom.reach > 0.0f
                          ? groom.reach / groom.unit
                          : std::numeric_limits<float>::infinity();
  inRows(strands.size(), [&](size_t i) {
    Root root = rootOf(i);
    uint32_t dice = hashed(uint32_t(i) ^ hashed(groom.seed + 1u));
    root.number = partOf(dice);
    dice = hashed(dice);
    const Vec at = skin.placeOf(root), up = skin.normalOf(root);
    const auto nearest = guidesNear.of<3>(at, up);
    if (!((skin.placeOf(guides[nearest[0].second]) - at).norm() <= reach)) {
      strands[i].length = 0.0f;
      return;
    }
    float shares[3] = {};
    Vec way = Vec::Zero();
    float all = 0.0f;
    for (int k = 0; k < 3; ++k)
      if (std::isfinite(nearest[size_t(k)].first)) {
        const float off = nearest[size_t(k)].first;
        shares[k] = 1.0f / (off * off + 1e-12f);
        all += shares[k];
        root.guides[size_t(k)] = nearest[size_t(k)].second;
      }
    for (int k = 0; k < 3; ++k) {
      shares[k] /= all;
      const Root &guide = guides[root.guides[size_t(k)]];
      way += shares[k] *
             ((skin.place(guide.corners[1]) - skin.place(guide.corners[0])) *
                  guide.way[0] +
              (skin.place(guide.corners[2]) - skin.place(guide.corners[0])) *
                  guide.way[1]);
    }
    root.shares = uint32_t(shares[0] * 65535.0f + 0.5f) |
                  (uint32_t(shares[1] * 65535.0f + 0.5f) << 16);
    // Of a fur that is combed, by the comb itself; else as its guides lie.
    skin.comb(root, made->_areMetres ? way : comb,
              (partOf(dice) * 2.0f - 1.0f) * spread);
    strands[i] = root;
  });

  // Of those left the first few are spread evenly, too.
  const size_t all = strands.size();
  std::erase_if(strands, [](const Root &root) { return root.length == 0.0f; });
  if (strands.empty())
    return nullptr;
  made->_area *= float(strands.size()) / float(all);

  if (groom.clumpSize > 0.0f) {
    const double most = double(strands.size()) / 4.0;
    const size_t middles = size_t(std::clamp(
        double(made->_area) / (double(groom.clumpSize) * groom.clumpSize), 1.0,
        std::max(most, 1.0)));
    const Near middlesNear(skin, {strands.data(), middles});
    inRows(strands.size(), [&](size_t i) {
      strands[i].clump = i < middles ? uint32_t(i)
                                     : middlesNear
                                           .of<1>(skin.placeOf(strands[i]),
                                                  skin.normalOf(strands[i]))[0]
                                           .second;
    });
  } else {
    for (size_t i = 0; i < strands.size(); ++i)
      strands[i].clump = uint32_t(i);
  }
  return made;
}
