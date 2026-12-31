#include <core/PhMesh3d.hpp>
#include <core/PhMeshExtrude.hpp>
#include <core/PhMeshModify.hpp>
#include <core/PhMeshRebuild.hpp>
#include <core/PhPrimitiveMesh3d.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <numbers>
#include <tuple>
#include <vector>

#include <gtest/gtest.h>

// What gives a mesh other triangles: it is as large as the arithmetic says,
// closed where it is said to be, and faces out.
namespace {

using Mesh = PhMeshRebuild::Mesh;
using PhMeshRebuild::Layout;

const uint32_t *indicesOf(const Mesh &mesh) {
  return reinterpret_cast<const uint32_t *>(mesh->indexData().data());
}
size_t trianglesIn(const Mesh &mesh) { return mesh->indexCount() / 3; }

// Edges of only one triangle, points taken by where they are.
int openEdges(const Mesh &mesh) {
  using Place = std::tuple<int, int, int>;
  const auto at = [&](uint32_t v) {
    const PhVector3f &p = mesh->vertices()[v].position;
    return Place(std::lround(p.x() * 20000), std::lround(p.y() * 20000),
                 std::lround(p.z() * 20000));
  };
  std::map<std::pair<Place, Place>, int> edges;
  const uint32_t *index = indicesOf(mesh);
  for (uint32_t i = 0; i + 2 < mesh->indexCount(); i += 3)
    for (int k = 0; k < 3; ++k) {
      const Place a = at(index[i + k]), b = at(index[i + (k + 1) % 3]);
      if (a != b)
        ++edges[std::minmax(a, b)];
    }
  return static_cast<int>(std::ranges::count_if(
      edges, [](const auto &edge) { return edge.second % 2; }));
}

// The volume within; the engine's meshes face out with it above 0.
double volumeOf(const Mesh &mesh) {
  double sum = 0.0;
  const uint32_t *index = indicesOf(mesh);
  for (uint32_t i = 0; i + 2 < mesh->indexCount(); i += 3)
    sum += mesh->vertices()[index[i]].position.dot(
               mesh->vertices()[index[i + 1]].position.cross(
                   mesh->vertices()[index[i + 2]].position)) /
           6.0;
  return sum;
}

// How far a normal is off the triangles it is drawn on, at worst, as a cosine.
float worstNormal(const Mesh &mesh) {
  float worst = 1.0f;
  const uint32_t *index = indicesOf(mesh);
  for (uint32_t i = 0; i + 2 < mesh->indexCount(); i += 3) {
    const auto &a = mesh->vertices()[index[i]],
               &b = mesh->vertices()[index[i + 1]],
               &c = mesh->vertices()[index[i + 2]];
    const PhVector3f cross =
        (b.position - a.position).cross(c.position - a.position);
    if (cross.length() < 1e-9f)
      continue;
    for (const auto *v : {&a, &b, &c})
      worst = std::min(worst, cross.normalized().dot(v->normal));
  }
  return worst;
}

const double kSphere = 4.0 / 3.0 * std::numbers::pi * 0.125; // of radius 0.5

double areaOf(const Mesh &mesh) {
  double sum = 0.0;
  const uint32_t *index = indicesOf(mesh);
  for (uint32_t i = 0; i + 2 < mesh->indexCount(); i += 3) {
    const auto at = [&](uint32_t k) {
      return mesh->vertices()[index[i + k]].position;
    };
    sum += (at(1) - at(0)).cross(at(2) - at(0)).length() * 0.5;
  }
  return sum;
}

// Without the triangles `drop` says.
Mesh without(const Mesh &mesh,
             const std::function<bool(const PhVector3f &middle)> &drop) {
  std::vector<uint32_t> kept;
  const uint32_t *index = indicesOf(mesh);
  for (uint32_t i = 0; i + 2 < mesh->indexCount(); i += 3) {
    PhVector3f middle = PhVector3f::Zero();
    for (int k = 0; k < 3; ++k)
      middle = middle + mesh->vertices()[index[i + k]].position / 3.0f;
    if (!drop(middle))
      kept.insert(kept.end(), index + i, index + i + 3);
  }
  auto out = std::make_shared<PhMesh3d>();
  out->setVertexData(mesh->vertexData(), mesh->vertexCount());
  out->setIndexData(PhByteArray(reinterpret_cast<const uint8_t *>(kept.data()),
                                kept.size() * sizeof(uint32_t)),
                    static_cast<uint32_t>(kept.size()));
  return out;
}

PhMatrix4f movedBy(float x, float y, float z, float scale = 1.0f) {
  Eigen::Matrix4f m = Eigen::Matrix4f::Identity();
  m.topLeftCorner<3, 3>() *= scale;
  m.topRightCorner<3, 1>() = Eigen::Vector3f(x, y, z);
  return PhMatrix4f(m);
}

} // namespace

TEST(PhMeshRebuild, ACutBoxIsASmallerBox) {
  const Mesh box = PhPrimitiveMesh3d::makeBoxGeometry(1, 1, 1);
  int left = -1;
  const Mesh half =
      PhMeshRebuild::cut(box, {.from = -0.25f, .to = 0.25f}, true, 3, &left);
  EXPECT_EQ(left, 0);
  EXPECT_EQ(openEdges(half), 0);
  EXPECT_NEAR(volumeOf(half), 0.5, 1e-5);
  EXPECT_NEAR(areaOf(half), 4.0, 1e-4);
  EXPECT_GT(worstNormal(half), 0.999f);
  EXPECT_EQ(half->subMeshes().back().materialSlotIndex, 3u);
  // Not closed there is nothing but the sides.
  const Mesh open =
      PhMeshRebuild::cut(box, {.from = -0.25f, .to = 0.25f}, false);
  EXPECT_NEAR(areaOf(open), 2.0, 1e-4);
  EXPECT_GT(openEdges(open), 0);
  // Slanted, through the middle.
  const Mesh slanted = PhMeshRebuild::cut(
      box, {.way = PhVector3f(1.0f, 2.0f, 3.0f), .from = 0.0f}, true);
  EXPECT_EQ(openEdges(slanted), 0);
  EXPECT_NEAR(volumeOf(slanted), 0.5, 1e-5);
  EXPECT_GT(worstNormal(slanted), 0.999f);

  // Nothing to cut, nothing done; and nothing left.
  EXPECT_EQ(PhMeshRebuild::cut(box, {.from = -0.5f, .to = 0.5f}, true), box);
  EXPECT_FALSE(PhMeshRebuild::cut(box, {.from = 0.6f}, true)->isValid());
}

TEST(PhMeshRebuild, ACutMayGoAlongEdgesAndThroughHoles) {
  // Points of its own exactly in the plane.
  const Mesh fine = PhMeshModify::subdivide(
      PhPrimitiveMesh3d::makeBoxGeometry(1, 1, 1), 3, false);
  const Mesh half = PhMeshRebuild::cut(fine, {.from = 0.0f}, true);
  EXPECT_EQ(openEdges(half), 0);
  EXPECT_NEAR(volumeOf(half), 0.5, 1e-5);
  EXPECT_NEAR(areaOf(half), 4.0, 1e-4);

  // A ring, cut into two feet: its face is two rounds; level, one with a hole.
  const Mesh ring = PhMeshRebuild::surfaceOf(
      [](const PhVector3f &p) {
        const double q = std::hypot(p.x(), p.y()) - 0.6;
        return 0.2 - std::hypot(q, double(p.z()));
      },
      PhVector3f(2, 2, 2), 0.04f);
  const double whole = volumeOf(ring);
  EXPECT_NEAR(whole, 2.0 * std::numbers::pi * std::numbers::pi * 0.6 * 0.04,
              0.03);
  for (const PhVector3f &way : {PhVector3f(0, 1, 0), PhVector3f(0, 0, 1)}) {
    const Mesh part =
        PhMeshRebuild::cut(ring, {.way = way, .from = 0.0f}, true);
    EXPECT_EQ(openEdges(part), 0);
    EXPECT_NEAR(volumeOf(part), whole / 2.0, whole * 0.01);
  }
}

TEST(PhMeshRebuild, HolesAreClosed) {
  const Mesh ball = PhMeshModify::subdivide(
      PhPrimitiveMesh3d::makeBoxGeometry(1, 1, 1), 4, true);
  const Mesh torn = without(ball, [](const PhVector3f &at) {
    return at.y() > 0.25f || (at.x() > 0.33f);
  });
  ASSERT_GT(openEdges(torn), 0);
  PhMeshRebuild::Holes holes;
  const Mesh closed = PhMeshRebuild::closeHoles(torn, 0, &holes);
  EXPECT_GE(holes.found, 1);
  EXPECT_EQ(holes.closed, holes.found);
  EXPECT_EQ(openEdges(closed), 0);
  EXPECT_GT(volumeOf(closed), volumeOf(ball) * 0.5);
  EXPECT_LT(volumeOf(closed), volumeOf(ball));

  // Only the small one.
  const Mesh two = without(ball, [](const PhVector3f &at) {
    return at.y() > 0.2f || (at.y() < -0.3f && std::abs(at.x()) < 0.05f &&
                             std::abs(at.z()) < 0.05f);
  });
  const Mesh one = PhMeshRebuild::closeHoles(two, 20, &holes);
  EXPECT_EQ(holes.found, 2);
  EXPECT_EQ(holes.closed, 1);
  EXPECT_LT(openEdges(one), openEdges(two));
  EXPECT_GT(openEdges(one), 0);
  EXPECT_EQ(PhMeshRebuild::closeHoles(ball, 0, &holes), ball);
  EXPECT_EQ(holes.found, 0);
}

TEST(PhMeshRebuild, RemeshKeepsTheShape) {
  const Mesh box = PhPrimitiveMesh3d::makeBoxGeometry(1, 1, 1);
  float used = 0.0f;
  const Mesh made = PhMeshRebuild::remesh(box, 0.05f, 0.0f, 160, &used);
  EXPECT_FLOAT_EQ(used, 0.05f);
  EXPECT_EQ(openEdges(made), 0);
  EXPECT_NEAR(volumeOf(made), 1.0, 0.02);
  EXPECT_NEAR(made->localBounds().max.x(), 0.5f, 0.02f);
  EXPECT_GT(trianglesIn(made), 4000u);
  // Triangles of one size.
  const double each = areaOf(made) / static_cast<double>(trianglesIn(made));
  EXPECT_NEAR(each, 0.05 * 0.05 / 2.0, 0.0003);

  // Thicker all over.
  EXPECT_NEAR(PhMeshRebuild::remesh(box, 0.05f, 0.2f)->localBounds().max.x(),
              0.7f, 0.01f);
  // A ball stays one.
  const Mesh ball = PhMeshModify::subdivide(box, 4, true);
  const Mesh larger = PhMeshRebuild::remesh(ball, 0.03f, 0.4f);
  EXPECT_EQ(openEdges(larger), 0);
  EXPECT_GT(worstNormal(larger), 0.95f);
  for (const auto &vertex : larger->vertices()) {
    float least = 10.0f;
    for (const auto &other : ball->vertices())
      least = std::min(least, (vertex.position - other.position).length());
    ASSERT_NEAR(least, 0.4f, 0.02f);
  }
  // As coarse as it must be.
  PhMeshRebuild::remesh(box, 0.001f, 0.0f, 20, &used);
  EXPECT_FLOAT_EQ(used, 0.05f);
}

TEST(PhMeshRebuild, RemeshMakesPartsOne) {
  const Mesh box = PhPrimitiveMesh3d::makeBoxGeometry(1, 1, 1);
  const PhMeshRebuild::Part parts[] = {{box, movedBy(0, 0, 0)},
                                       {box, movedBy(0.5f, 0, 0)}};
  const Mesh both = PhMeshRebuild::join(parts);
  EXPECT_NEAR(volumeOf(both), 2.0, 1e-4);
  const Mesh made = PhMeshRebuild::remesh(both, 0.05f);
  EXPECT_NEAR(volumeOf(made), 1.5, 0.03);
  EXPECT_NEAR(areaOf(made), 8.0, 0.3) << "nothing is left inside";

  // A sheet has no inside, but it gets one.
  const Mesh sheet =
      without(box, [](const PhVector3f &at) { return at.y() < 0.49f; });
  EXPECT_FALSE(PhMeshRebuild::remesh(sheet, 0.05f)->isValid());
  const Mesh thick = PhMeshRebuild::remesh(sheet, 0.05f, 0.1f);
  EXPECT_EQ(openEdges(thick), 0);
  EXPECT_NEAR(volumeOf(thick), 0.2 + 4 * 0.5 * std::numbers::pi * 0.01, 0.02);
  // And one hole does not turn it inside out.
  const Mesh pierced =
      without(PhMeshModify::subdivide(box, 3, false), [](const PhVector3f &at) {
        return at.y() > 0.49f && std::abs(at.x()) < 0.13f &&
               std::abs(at.z()) < 0.13f;
      });
  EXPECT_NEAR(volumeOf(PhMeshRebuild::remesh(pierced, 0.05f)), 1.0, 0.03);
}

TEST(PhMeshRebuild, RemeshCarriesColors) {
  const Mesh box = PhMeshModify::subdivide(
      PhPrimitiveMesh3d::makeBoxGeometry(1, 1, 1), 3, false);
  std::vector<PhMesh3d::Vertex> vertices(box->vertices().begin(),
                                         box->vertices().end());
  for (auto &vertex : vertices)
    vertex.color = PhColor(vertex.position.x() + 0.5f, 0.0f, 0.0f, 1.0f);
  auto colored = std::make_shared<PhMesh3d>();
  colored->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(vertices[0])),
      static_cast<uint32_t>(vertices.size()));
  colored->setIndexData(box->indexData(), box->indexCount());
  const Mesh remeshed = PhMeshRebuild::remesh(colored, 0.05f);
  for (const auto &vertex : remeshed->vertices())
    ASSERT_NEAR(vertex.color.r, vertex.position.x() + 0.5f, 0.051f)
        << "off by a cell at most, where an edge got round";
}

TEST(PhMeshRebuild, JoinedPartsFaceOutAndKeepTheirMaterials) {
  const Mesh box = PhPrimitiveMesh3d::makeBoxGeometry(1, 1, 1);
  Eigen::Matrix4f mirrored = Eigen::Matrix4f::Identity();
  mirrored(0, 0) = -2.0f;
  mirrored(0, 3) = 5.0f;
  const PhMeshRebuild::Part parts[] = {{box, movedBy(0, 0, 0)},
                                       {box, PhMatrix4f(mirrored), 4}};
  const Mesh both = PhMeshRebuild::join(parts);
  EXPECT_EQ(trianglesIn(both), 24u);
  EXPECT_NEAR(volumeOf(both), 3.0, 1e-4);
  EXPECT_GT(worstNormal(both), 0.999f);
  EXPECT_NEAR(both->localBounds().max.x(), 6.0f, 1e-5f);
  EXPECT_EQ(both->subMeshes().front().materialSlotIndex, 0u);
  EXPECT_EQ(both->subMeshes().back().materialSlotIndex, 4u);
}

TEST(PhMeshRebuild, AFormulaIsASolid) {
  const auto ball = [](const PhVector3f &p) {
    return 0.5 - std::sqrt(p.x() * p.x() + p.y() * p.y() + p.z() * p.z());
  };
  float used = 0.0f;
  const Mesh made =
      PhMeshRebuild::surfaceOf(ball, PhVector3f(2, 2, 2), 0.04f, 96, &used);
  EXPECT_FLOAT_EQ(used, 0.04f);
  EXPECT_EQ(openEdges(made), 0);
  EXPECT_NEAR(volumeOf(made), kSphere, kSphere * 0.02);
  EXPECT_GT(worstNormal(made), 0.95f);
  // Cut off by its box, and closed there.
  const Mesh half =
      PhMeshRebuild::surfaceOf(ball, PhVector3f(2, 0.4f, 2), 0.04f);
  EXPECT_EQ(openEdges(half), 0);
  EXPECT_NEAR(half->localBounds().max.y(), 0.2f, 0.01f);
  const double slice =
      std::numbers::pi * 0.4 * (0.25 - 0.04 / 3.0); // between -0.2 and 0.2
  EXPECT_NEAR(volumeOf(half), slice, slice * 0.05);
  // What is solid everywhere is the box, and what is no number is not solid.
  EXPECT_NEAR(
      volumeOf(PhMeshRebuild::surfaceOf([](const PhVector3f &) { return 1.0; },
                                        PhVector3f(1, 1, 1), 0.05f)),
      1.0, 0.02);
  EXPECT_FALSE(
      PhMeshRebuild::surfaceOf([](const PhVector3f &) { return std::nan(""); },
                               PhVector3f(1, 1, 1), 0.05f)
          ->isValid());
}

TEST(PhMeshRebuild, APictureLiesOnTheMesh) {
  const Mesh box = PhPrimitiveMesh3d::makeBoxGeometry(2, 2, 2);
  // Every side has all of the picture, the right way up.
  const Mesh sides =
      PhMeshRebuild::layOut(box, Layout::Box, 0, true, PhVector2f(1, 1));
  for (const auto &vertex : sides->vertices()) {
    const auto &at = vertex.position;
    const auto &uv = vertex.texCoord;
    if (std::abs(vertex.normal.y()) < 0.5f) {
      EXPECT_NEAR(uv.y(), 0.5f - at.y() * 0.5f, 1e-5f);
    }
    // To the right as one sees it from outside.
    const PhVector3f right = PhVector3f(0.0f, 1.0f, 0.0f).cross(vertex.normal);
    if (std::abs(vertex.normal.y()) < 0.5f) {
      EXPECT_NEAR(uv.x(), 0.5f + at.dot(right) * 0.5f, 1e-5f);
    }
  }
  // Once a unit, twice as often.
  const Mesh thrown =
      PhMeshRebuild::layOut(box, Layout::Flat, 2, false, PhVector2f(2, 2));
  for (const auto &vertex : thrown->vertices()) {
    EXPECT_NEAR(vertex.texCoord.x(), vertex.position.x() * 2.0f, 1e-5f);
    EXPECT_NEAR(vertex.texCoord.y(), -vertex.position.y() * 2.0f, 1e-5f);
  }

  // Around a ball no triangle goes back across the whole picture.
  const Mesh ball = PhMeshModify::subdivide(box, 4, true);
  for (const Layout layout : {Layout::Sphere, Layout::Cylinder}) {
    const Mesh globe =
        PhMeshRebuild::layOut(ball, layout, 1, true, PhVector2f(1, 1));
    EXPECT_EQ(trianglesIn(globe), trianglesIn(ball));
    const uint32_t *index = indicesOf(globe);
    for (uint32_t i = 0; i < globe->indexCount(); i += 3) {
      float least = 2.0f, most = -2.0f;
      for (int k = 0; k < 3; ++k) {
        const float u = globe->vertices()[index[i + k]].texCoord.x();
        least = std::min(least, u);
        most = std::max(most, u);
      }
      ASSERT_LT(most - least, 0.51f);
    }
    for (const auto &vertex : globe->vertices())
      if (vertex.position.z() > 0.1f && std::abs(vertex.position.x()) < 1e-4f &&
          std::abs(vertex.position.y()) < 0.5f)
        EXPECT_NEAR(vertex.texCoord.x(), 0.5f, 1e-3f)
            << "its middle is in front";
  }
}

// Together the pieces are what there was: nothing is lost, and nothing twice.
TEST(PhMeshRebuild, WhatIsBrokenIsAllThereInClosedPieces) {
  const Mesh ball = PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 32, 16);
  const Mesh ring = PhPrimitiveMesh3d::makeTorusGeometry(1.0f, 0.3f, 32, 16);
  const Mesh box = PhPrimitiveMesh3d::makeBoxGeometry(1, 2, 3);
  for (const Mesh &mesh : {ball, ring, box}) {
    const auto seeds = PhMeshRebuild::scatter(mesh, 40, 7);
    ASSERT_EQ(seeds.size(), 40u);
    PhMeshRebuild::Break how{.slot = 1};
    const auto pieces = PhMeshRebuild::fracture(mesh, seeds, how);
    EXPECT_EQ(how.left, 0);
    EXPECT_GE(pieces.size(), 30u);
    double volume = 0.0;
    for (const Mesh &piece : pieces) {
      EXPECT_EQ(openEdges(piece), 0);
      const double own = volumeOf(piece);
      EXPECT_GT(own, 0.0);
      volume += own;
      // Each about one seed.
      PhVector3f middle = PhVector3f::Zero();
      for (const auto &vertex : piece->vertices())
        middle = middle + vertex.position / float(piece->vertexCount());
      const auto nearest =
          std::ranges::min_element(seeds, {}, [&](const PhVector3f &seed) {
            return (seed - middle).norm();
          });
      for (const auto &vertex : piece->vertices()) {
        const float own = (vertex.position - *nearest).norm();
        for (const PhVector3f &other : seeds)
          ASSERT_GT((vertex.position - other).norm(), own - 1e-4f);
      }
    }
    EXPECT_NEAR(volume, volumeOf(mesh), volumeOf(mesh) * 1e-4);

    // The same again, wherever it runs and by however many, and otherwise by
    // another number.
    PhMeshRebuild::Break again{.slot = 1, .threads = 4};
    const auto twice = PhMeshRebuild::fracture(
        mesh, PhMeshRebuild::scatter(mesh, 40, 7), again);
    ASSERT_EQ(twice.size(), pieces.size());
    for (size_t i = 0; i < twice.size(); ++i)
      EXPECT_TRUE(std::ranges::equal(
          twice[i]->vertices(), pieces[i]->vertices(), {},
          &PhMesh3d::Vertex::position, &PhMesh3d::Vertex::position));
    EXPECT_NE(PhMeshRebuild::scatter(mesh, 40, 8)[0].x(), seeds[0].x());

    // With cracks between them there is less.
    PhMeshRebuild::Break wide{.gap = 0.02f};
    double rest = 0.0;
    for (const Mesh &piece : PhMeshRebuild::fracture(mesh, seeds, wide))
      rest += volumeOf(piece);
    EXPECT_LT(rest, volume * 0.98);
    EXPECT_GT(rest, volume * 0.5);
  }
}

// However it breaks, all of it is there, once.
TEST(PhMeshRebuild, EachPatternBreaksAllOfIt) {
  const Mesh pane = PhPrimitiveMesh3d::makeBoxGeometry(2, 1, 0.05f);
  const Mesh ball = PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 32, 16);
  for (const Mesh &mesh : {pane, ball})
    for (const PhBreakKind kind :
         {PhBreakKind::Even, PhBreakKind::Impact, PhBreakKind::Glass,
          PhBreakKind::Wood, PhBreakKind::Bricks}) {
      SCOPED_TRACE(static_cast<int>(kind));
      PhBreakPattern pattern;
      pattern.kind = kind;
      pattern.count = 60;
      pattern.center = {0.3f, 0.1f, 0.0f};
      if (mesh == ball)
        pattern.brick = {0.3f, 0.2f, 0.25f};
      PhMeshRebuild::Break how{.slot = 1};
      const auto pieces =
          PhMeshRebuild::fracture(mesh, pattern.cellsOn(mesh, 2000), how);
      EXPECT_EQ(how.left, 0);
      EXPECT_GT(pieces.size(), 25u);
      EXPECT_LT(pieces.size(), 130u);
      double volume = 0.0;
      for (const Mesh &piece : pieces) {
        EXPECT_EQ(openEdges(piece), 0);
        volume += volumeOf(piece);
      }
      EXPECT_NEAR(volume, volumeOf(mesh), volumeOf(mesh) * 1e-3);

      // Rough within, they still fill it, and still are closed.
      PhMeshRebuild::Break rough{.slot = 1, .rough = 0.01f};
      const auto others =
          PhMeshRebuild::fracture(mesh, pattern.cellsOn(mesh, 2000), rough);
      ASSERT_EQ(others.size(), pieces.size());
      volume = 0.0;
      uint32_t triangles = 0, before = 0;
      for (size_t i = 0; i < others.size(); ++i) {
        EXPECT_EQ(openEdges(others[i]), 0);
        volume += volumeOf(others[i]);
        triangles += others[i]->indexCount() / 3;
        before += pieces[i]->indexCount() / 3;
      }
      EXPECT_NEAR(volume, volumeOf(mesh), volumeOf(mesh) * 5e-3);
      EXPECT_GT(triangles, before);
    }
}

namespace {
// How large each is, and how far from where it was hit.
struct Lump {
  double volume;
  float away;
  PhVector3f sizes;
};
std::vector<Lump> lumpsOf(const Mesh &mesh, const PhBreakPattern &pattern) {
  PhMeshRebuild::Break how;
  std::vector<Lump> lumps;
  for (const Mesh &piece :
       PhMeshRebuild::fracture(mesh, pattern.cellsOn(mesh, 2000), how)) {
    const PhAABB &box = piece->localBounds();
    lumps.push_back({volumeOf(piece),
                     ((box.min + box.max) * 0.5f - pattern.center).norm(),
                     box.max - box.min});
  }
  return lumps;
}
} // namespace

TEST(PhMeshRebuild, PiecesAreSmallWhereItWasHit) {
  const Mesh slab = PhPrimitiveMesh3d::makeBoxGeometry(2, 2, 0.1f);
  for (const PhBreakKind kind : {PhBreakKind::Impact, PhBreakKind::Glass}) {
    PhBreakPattern pattern;
    pattern.kind = kind;
    pattern.count = 100;
    pattern.center = {0.5f, 0.0f, 0.0f};
    auto lumps = lumpsOf(slab, pattern);
    std::ranges::sort(lumps, {}, &Lump::away);
    const size_t third = lumps.size() / 3;
    double near = 0.0, far = 0.0;
    for (size_t i = 0; i < third; ++i) {
      near += lumps[i].volume;
      far += lumps[lumps.size() - 1 - i].volume;
    }
    EXPECT_LT(near * 4.0, far) << static_cast<int>(kind);
  }
}

TEST(PhMeshRebuild, WoodSplintersAlongTheGrain) {
  PhBreakPattern pattern;
  pattern.kind = PhBreakKind::Wood;
  pattern.count = 80;
  pattern.grain = {1.0f, 0.0f, 0.0f};
  pattern.longer = 5.0f;
  double along = 0.0, across = 0.0;
  for (const Lump &lump :
       lumpsOf(PhPrimitiveMesh3d::makeBoxGeometry(1, 1, 1), pattern)) {
    along += lump.sizes.x();
    across += (lump.sizes.y() + lump.sizes.z()) * 0.5;
  }
  EXPECT_GT(along, across * 2.0);
}

TEST(PhMeshRebuild, BricksAreLaidHalfABrickOnEachRow) {
  const Mesh wall = PhPrimitiveMesh3d::makeBoxGeometry(2, 1, 0.2f);
  PhBreakPattern pattern;
  pattern.kind = PhBreakKind::Bricks;
  pattern.brick = {0.5f, 0.25f, 0.2f};
  // 4 in a row and 5 in the next, two of them halves, in 4 rows.
  const auto lumps = lumpsOf(wall, pattern);
  EXPECT_EQ(lumps.size(), 18u);
  size_t halves = 0;
  for (const Lump &lump : lumps) {
    EXPECT_NEAR(lump.sizes.y(), 0.25f, 1e-4f);
    halves += lump.sizes.x() < 0.3f;
  }
  EXPECT_EQ(halves, 4u);
  // Too many of them are larger rather than more.
  PhMeshRebuild::Break how;
  pattern.brick = {0.01f, 0.01f, 0.01f};
  EXPECT_LE(
      PhMeshRebuild::fracture(wall, pattern.cellsOn(wall, 300), how).size(),
      300u);
}

TEST(PhMeshRebuild, PartsThatDoNotHangTogetherAreSeveral) {
  const Mesh box = PhPrimitiveMesh3d::makeBoxGeometry(1, 1, 1);
  const std::vector<PhMeshRebuild::Part> parts{{box, movedBy(-2, 0, 0)},
                                               {box, movedBy(2, 0, 0), 1}};
  const Mesh two = PhMeshRebuild::join(parts);
  PhMeshRebuild::Break how{.slot = 2};
  const PhVector3f seeds[] = {{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.4f}};
  const auto pieces = PhMeshRebuild::fracture(two, seeds, how);
  ASSERT_EQ(pieces.size(), 4u);
  for (const Mesh &piece : pieces) {
    EXPECT_EQ(openEdges(piece), 0);
    EXPECT_NEAR(piece->localBounds().max.x() - piece->localBounds().min.x(),
                1.0f, 1e-5f);
    ASSERT_EQ(piece->subMeshes().size(), 2u);
    EXPECT_EQ(piece->subMeshes().back().materialSlotIndex, 2u);
  }
  std::vector<PhMeshRebuild::Part> all;
  for (const Mesh &piece : pieces)
    all.push_back({piece, movedBy(0, 0, 0)});
  const Mesh whole = PhMeshRebuild::bySlot(PhMeshRebuild::join(all));
  ASSERT_EQ(whole->subMeshes().size(), 3u);
  EXPECT_NEAR(volumeOf(whole), 2.0, 1e-4);

  // Two in one place are one.
  const PhVector3f same[] = {{0.1f, 0.0f, 0.0f}, {0.1f, 0.0f, 0.0f}};
  EXPECT_EQ(PhMeshRebuild::fracture(box, same, how).size(), 1u);
}

// Fine and into many, there is still none that a cut leaves open.
TEST(PhMeshRebuild, ManySmallPiecesAreClosedToo) {
  const Mesh ball = PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 128, 64);
  PhMeshRebuild::Break how{.threads = 4};
  const auto pieces =
      PhMeshRebuild::fracture(ball, PhMeshRebuild::scatter(ball, 1000, 1), how);
  EXPECT_EQ(how.left, 0);
  EXPECT_GE(pieces.size(), 990u);
  double volume = 0.0;
  for (const Mesh &piece : pieces)
    volume += volumeOf(piece);
  EXPECT_NEAR(volume, volumeOf(ball), volumeOf(ball) * 1e-3);
}

TEST(PhMeshRebuild, FacesArePushedOutOnSidesOfTheirOwn) {
  const Mesh box = PhPrimitiveMesh3d::makeBoxGeometry(1, 1, 1);
  const auto pushed = [&](PhMeshRebuild::Push push, int faces, double volume) {
    int count = 0;
    const Mesh made = PhMeshRebuild::extrude(box, push, &count);
    EXPECT_EQ(count, faces);
    EXPECT_EQ(openEdges(made), 0);
    EXPECT_NEAR(volumeOf(made), volume, 1e-5);
    EXPECT_GT(worstNormal(made), 0.99f);
    return made;
  };
  // The box, and one half as deep on each side of it.
  const Mesh cross = pushed({.distance = 0.5f, .slot = 2}, 6, 4.0);
  ASSERT_EQ(cross->subMeshes().size(), 2u);
  EXPECT_EQ(cross->subMeshes().back().materialSlotIndex, 2u);
  EXPECT_EQ(trianglesIn(cross), 12u + 6u * 4u * 2u);
  EXPECT_NEAR(cross->localBounds().max.x(), 1.0f, 1e-6f);
  pushed({.distance = 0.5f, .within = -1.0f}, 12, 4.0);
  pushed({.distance = -0.1f}, 6, 0.4);
  // To a point each: pyramids.
  int count = 0;
  const Mesh star =
      PhMeshRebuild::extrude(box, {.distance = 0.5f, .inset = 1.0f}, &count);
  EXPECT_EQ(openEdges(star), 0);
  EXPECT_NEAR(volumeOf(star), 2.0, 1e-5);

  // Some of them, the same ones again, and others by another number.
  const Mesh ball = PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 32, 16);
  const auto some = [&](uint32_t seed) {
    return PhMeshRebuild::extrude(ball,
                                  {.distance = 0.1f,
                                   .within = -1.0f,
                                   .share = 0.5f,
                                   .spread = 1.0f,
                                   .seed = seed},
                                  &count);
  };
  const Mesh one = some(1);
  EXPECT_NEAR(count, 480, 60);
  EXPECT_EQ(openEdges(one), 0);
  EXPECT_GT(volumeOf(one), volumeOf(ball));
  EXPECT_DOUBLE_EQ(volumeOf(some(1)), volumeOf(one));
  EXPECT_NE(volumeOf(some(2)), volumeOf(one));

  // As one, all of a ball only grows; and none is no change.
  const Mesh grown =
      PhMeshRebuild::extrude(ball, {.distance = 0.5f, .within = 180.0f});
  // But for the ones at the poles that are nothing.
  EXPECT_EQ(trianglesIn(grown), 32u * 15u * 2u);
  EXPECT_EQ(openEdges(grown), 0);
  EXPECT_NEAR(grown->localBounds().max.y(), 1.0f, 1e-3f);
  EXPECT_EQ(PhMeshRebuild::extrude(box, {.share = 0.0f}), box);
  EXPECT_EQ(PhMeshRebuild::extrude(box, {.distance = 0.0f}), box);
}

TEST(PhMeshRebuild, EdgesAreCutOffStraight) {
  const Mesh box = PhPrimitiveMesh3d::makeBoxGeometry(1, 1, 1);
  int count = 0;
  const Mesh cut =
      PhMeshRebuild::bevel(box, {.width = 0.1f, .steps = 1, .slot = 2}, &count);
  EXPECT_EQ(count, 12);
  EXPECT_EQ(openEdges(cut), 0);
  EXPECT_GT(worstNormal(cut), 0.999f);
  // Two triangles a face and an edge, one a corner.
  EXPECT_EQ(trianglesIn(cut), 6u * 2u + 12u * 2u + 8u);
  // A prism off each edge, and five sixths of the cube at each corner.
  EXPECT_NEAR(volumeOf(cut), 1.0 - 12 * 0.005 * 0.8 - 8 * 0.001 * 5 / 6, 1e-5);
  EXPECT_NEAR(cut->localBounds().max.x(), 0.5f, 1e-6f);
  ASSERT_EQ(cut->subMeshes().size(), 2u);
  EXPECT_EQ(cut->subMeshes()[1].materialSlotIndex, 2u);

  EXPECT_EQ(PhMeshRebuild::bevel(box, {.width = 0.0f}), box);
  EXPECT_EQ(PhMeshRebuild::bevel(box, {.over = 91.0f}), box);
  // The end of a sheet is no edge.
  const Mesh sheet = PhPrimitiveMesh3d::makePlaneGeometry();
  EXPECT_EQ(PhMeshRebuild::bevel(sheet, {}), sheet);
}

TEST(PhMeshRebuild, EdgesAreRounded) {
  const Mesh box = PhPrimitiveMesh3d::makeBoxGeometry(1, 1, 1);
  const Mesh round = PhMeshRebuild::bevel(box, {.width = 0.1f, .steps = 8});
  EXPECT_EQ(openEdges(round), 0);
  EXPECT_GT(worstNormal(round), 0.98f);
  // All of it is a tenth away from a box of 0.8.
  for (const auto &vertex : round->vertices()) {
    const PhVector3f &p = vertex.position;
    const PhVector3f away(p.x() - std::clamp(p.x(), -0.4f, 0.4f),
                          p.y() - std::clamp(p.y(), -0.4f, 0.4f),
                          p.z() - std::clamp(p.z(), -0.4f, 0.4f));
    ASSERT_NEAR(away.length(), 0.1f, 1e-4f);
    ASSERT_GT(away.normalized().dot(vertex.normal), 0.999f);
  }
  const double pi = std::numbers::pi;
  EXPECT_NEAR(volumeOf(round),
              0.512 + 6 * 0.064 + 12 * 0.8 * pi * 0.0025 + 4 / 3. * pi * 0.001,
              1e-3);
  // With more than there is room for, it is a ball.
  const Mesh ball = PhMeshRebuild::bevel(box, {.width = 3.0f, .steps = 16});
  EXPECT_EQ(openEdges(ball), 0);
  EXPECT_NEAR(volumeOf(ball), kSphere, 0.01);
  for (const auto &vertex : ball->vertices())
    ASSERT_NEAR(vertex.position.length(), 0.5f, 0.01f);
}

TEST(PhMeshRebuild, OnlyEdgesThatBendAreCut) {
  // The rims of a cylinder, and not its side.
  const Mesh cylinder = PhPrimitiveMesh3d::makeCylinderGeometry(0.5f, 1.0f, 32);
  int count = 0;
  const Mesh cut =
      PhMeshRebuild::bevel(cylinder, {.width = 0.1f, .steps = 1}, &count);
  EXPECT_EQ(count, 64);
  EXPECT_EQ(openEdges(cut), 0);
  // A prism of 32 sides, and a frustum at each end of it.
  const double inner = 0.5 * std::cos(std::numbers::pi / 32) - 0.1,
               outer = inner + 0.1, area = 32 * std::tan(std::numbers::pi / 32);
  EXPECT_NEAR(
      volumeOf(cut),
      area * (outer * outer * 0.8 +
              2 * 0.1 / 3 * (outer * outer + inner * inner + outer * inner)),
      1e-4);
  // Its side is as round as it was.
  EXPECT_NEAR(worstNormal(cut), worstNormal(cylinder), 0.01f);

  // As wide as it is weighed: the edges below keep theirs.
  const Mesh box = PhPrimitiveMesh3d::makeBoxGeometry(1, 1, 1);
  std::vector<float> much;
  for (const auto &vertex : box->vertices())
    much.push_back(vertex.position.y() > 0.0f ? 1.0f : 0.0f);
  const Mesh top =
      PhMeshRebuild::bevel(box, {.width = 0.1f, .steps = 4, .much = much});
  EXPECT_EQ(openEdges(top), 0);
  int below = 0;
  for (const auto &vertex : top->vertices())
    if (vertex.position.y() < -0.499f) {
      ++below;
      EXPECT_NEAR(std::abs(vertex.position.x()), 0.5f, 1e-5f);
    }
  EXPECT_GT(below, 0);
}

TEST(PhMeshRebuild, InnerCornersAreFilledAndThinPartsKeepTheirShape) {
  // An L, 0.2 thick, whose inner edge gets more where others get less.
  const auto solid = [](std::vector<PhVector2f> outline) {
    const std::vector<PhMeshExtrude::Outline> outlines{outline};
    return PhMeshExtrude::meshOf(PhMeshExtrude::extrude(outlines, {}), 0);
  };
  const std::vector<PhVector2f> shape{{0, 0},       {1, 0},    {1, 0.2f},
                                      {0.2f, 0.2f}, {0.2f, 1}, {0, 1}};
  const Mesh l = solid(shape);
  ASSERT_NEAR(volumeOf(l), 0.36, 1e-5);
  for (const int steps : {1, 2, 5}) {
    SCOPED_TRACE(steps);
    int count = 0;
    const Mesh made =
        PhMeshRebuild::bevel(l, {.width = 0.05f, .steps = steps}, &count);
    EXPECT_EQ(count, 18);
    EXPECT_EQ(openEdges(made), 0);
    EXPECT_GT(worstNormal(made), steps == 1 ? 0.999f : 0.7f);
    EXPECT_LT(volumeOf(made), 0.36);
    EXPECT_GT(volumeOf(made), 0.33);
  }
  // Its arms are 0.2 wide, so no more than half of that is taken off.
  const Mesh most = PhMeshRebuild::bevel(l, {.width = 1.0f, .steps = 4});
  EXPECT_EQ(openEdges(most), 0);
  EXPECT_GT(worstNormal(most), 0.0f) << "nothing is turned over";
  EXPECT_GT(volumeOf(most), 0.36 * 0.7);
  EXPECT_LE(most->localBounds().max.x(), l->localBounds().max.x() + 1e-5f);
}

TEST(PhMeshRebuild, AMirroredHalfMeetsItsImage) {
  const Mesh ball = PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 32, 16);
  for (int axis = 0; axis < 3; ++axis)
    for (const bool below : {false, true}) {
      const Mesh whole = PhMeshRebuild::mirror(ball, axis, 0.0f, true, below);
      EXPECT_EQ(openEdges(whole), 0);
      EXPECT_NEAR(volumeOf(whole), volumeOf(ball), 1e-4);
      EXPECT_GT(worstNormal(whole), 0.97f);
      // More than half of it, twice: two balls that run into one another, or
      // what is left where they do.
      const float at = below ? 0.2f : -0.2f;
      const Mesh long_ = PhMeshRebuild::mirror(ball, axis, at, true, below);
      EXPECT_EQ(openEdges(long_), 0);
      const auto size = long_->localBounds().max - long_->localBounds().min;
      EXPECT_NEAR(size.toEigen()[axis], 1.4f, 1e-4f);
      EXPECT_GT(volumeOf(long_), volumeOf(ball) * 1.2);
    }
  // All of it, twice, and a face that lies in the plane is not left within.
  const Mesh box = PhPrimitiveMesh3d::makeBoxGeometry(1, 1, 1);
  EXPECT_NEAR(volumeOf(PhMeshRebuild::mirror(box, 0, 2.0f, false, false)), 2.0,
              1e-5);
  const Mesh two = PhMeshRebuild::mirror(box, 0, 0.5f, true, true);
  EXPECT_NEAR(volumeOf(two), 2.0, 1e-5);
  EXPECT_EQ(trianglesIn(two), 20u);
  EXPECT_FALSE(PhMeshRebuild::mirror(box, 0, 0.7f, true, false)->isValid());
}
