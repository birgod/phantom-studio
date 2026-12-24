#include <core/PhMesh3d.hpp>
#include <core/PhMeshModify.hpp>
#include <core/PhMeshSimplify.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <math/PhNoise.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <numbers>
#include <tuple>
#include <vector>

#include <gtest/gtest.h>

// What is done to a mesh as a whole: it stays closed where it was, faces the
// way it faced, and is where the arithmetic says.
namespace {

using Mesh = PhMeshModify::Mesh;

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

// The mesh with no normals, as a file or a table may have it.
Mesh without(const Mesh &mesh) {
  auto made = std::make_shared<PhMesh3d>(*mesh);
  std::vector<PhMesh3d::Vertex> vertices(mesh->vertices().begin(),
                                         mesh->vertices().end());
  for (auto &vertex : vertices)
    vertex.normal = PhVector3f(0.0f, 0.0f, 0.0f);
  PhByteArray bytes(vertices.size() * sizeof(PhMesh3d::Vertex));
  std::memcpy(bytes.data(), vertices.data(), bytes.size());
  made->setVertexData(std::move(bytes), mesh->vertexCount());
  return made;
}
// One triangle in `every` the other way round.
Mesh flipped(const Mesh &mesh, uint32_t every) {
  auto made = std::make_shared<PhMesh3d>(*mesh);
  PhByteArray bytes = mesh->indexData();
  auto *index = reinterpret_cast<uint32_t *>(bytes.data());
  for (uint32_t i = 0; i + 2 < mesh->indexCount(); i += 3 * every)
    std::swap(index[i + 1], index[i + 2]);
  made->setIndexData(std::move(bytes), mesh->indexCount());
  return made;
}

const double kSphere = 4.0 / 3.0 * std::numbers::pi * 0.125; // of radius 0.5

} // namespace

TEST(PhMeshModify, SubdivideKeepsTheShapeOrRoundsIt) {
  const Mesh box = PhPrimitiveMesh3d::makeBoxGeometry(1, 1, 1);
  int reached = 0;
  const Mesh flat =
      PhMeshModify::subdivide(box, 3, false, 180, 1000000, &reached);
  EXPECT_EQ(reached, 3);
  EXPECT_EQ(trianglesIn(flat), 12u * 64);
  EXPECT_EQ(openEdges(flat), 0);
  EXPECT_NEAR(volumeOf(flat), 1.0, 1e-5);
  EXPECT_GT(worstNormal(flat), 0.999f);

  const Mesh round = PhMeshModify::subdivide(box, 3, true);
  EXPECT_EQ(trianglesIn(round), 12u * 64);
  EXPECT_EQ(openEdges(round), 0) << "its edges are cut in normals and UV";
  EXPECT_LT(volumeOf(round), 0.6);
  EXPECT_GT(volumeOf(round), 0.3);
  EXPECT_GT(worstNormal(round), 0.9f);

  // Every edge of a box bends by 90 degrees.
  const Mesh creased = PhMeshModify::subdivide(box, 3, true, 60.0f);
  EXPECT_NEAR(volumeOf(creased), 1.0, 1e-5);
  EXPECT_GT(worstNormal(creased), 0.999f);
}

TEST(PhMeshModify, SubdivideIsSmoothAcrossSeamsAndPoles) {
  for (const Mesh &mesh :
       {PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 16, 8),
        PhPrimitiveMesh3d::makeTorusGeometry(0.5f, 0.2f, 16, 8)}) {
    const Mesh round = PhMeshModify::subdivide(mesh, 2, true);
    EXPECT_EQ(openEdges(round), 0);
    EXPECT_GT(volumeOf(round), volumeOf(mesh) * 0.85);
    EXPECT_GT(worstNormal(round), 0.95f);
    // The texture is laid as before, but for the half of the cells at a pole
    // that had no area to lay it on.
    double before = 0.0, after = 0.0;
    for (const auto &[each, sum] : {std::pair(mesh, &before), {round, &after}})
      for (uint32_t i = 0; i + 2 < each->indexCount(); i += 3) {
        const auto uv = [&](int k) {
          return each->vertices()[indicesOf(each)[i + k]].texCoord;
        };
        const auto place = [&](int k) {
          return each->vertices()[indicesOf(each)[i + k]].position;
        };
        if (each == mesh && (place(0) == place(1) || place(1) == place(2) ||
                             place(2) == place(0)))
          continue;
        *sum += std::abs((uv(1).x() - uv(0).x()) * (uv(2).y() - uv(0).y()) -
                         (uv(2).x() - uv(0).x()) * (uv(1).y() - uv(0).y()));
      }
    EXPECT_NEAR(after, before, 0.001);
  }
}

TEST(PhMeshModify, SubdivideStopsAndKeepsParts) {
  Mesh box = PhPrimitiveMesh3d::makeBoxGeometry(1, 1, 1);
  box->clearSubMeshes();
  box->addSubMesh({0, 12, 0, 1});
  box->addSubMesh({12, 24, 0, 3});
  int reached = 0;
  const Mesh mesh = PhMeshModify::subdivide(box, 7, true, 180, 1000, &reached);
  EXPECT_EQ(reached, 3) << "12, 48, 192, 768";
  ASSERT_EQ(mesh->subMeshes().size(), 2u);
  EXPECT_EQ(mesh->subMeshes()[0].indexCount, 12u * 64);
  EXPECT_EQ(mesh->subMeshes()[1].firstIndex, 12u * 64);
  EXPECT_EQ(mesh->subMeshes()[1].materialSlotIndex, 3u);
  EXPECT_EQ(PhMeshModify::subdivide(box, 1, true, 180, 10), box);
}

TEST(PhMeshModify, SmoothTakesNoiseAndLeavesTheSize) {
  const Mesh ball = PhMeshModify::subdivide(
      PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 32, 16), 1, false);
  const Mesh rough = PhMeshModify::displace(ball, [&](const auto &vertex) {
    // By place, or a seam would have two.
    return 0.02f * float(PhNoise::smooth(vertex.position.x() * 37,
                                         vertex.position.y() * 37,
                                         vertex.position.z() * 37, 0.5));
  });
  EXPECT_EQ(openEdges(rough), 0);
  const auto spread = [](const Mesh &mesh) {
    double sum = 0.0, squares = 0.0;
    for (const auto &vertex : mesh->vertices()) {
      const double from = vertex.position.length();
      sum += from;
      squares += from * from;
    }
    const double count = mesh->vertexCount();
    return std::sqrt(squares / count - sum * sum / count / count);
  };
  const Mesh even = PhMeshModify::smooth(rough, 10, 0.7f, true);
  EXPECT_EQ(openEdges(even), 0);
  EXPECT_LT(spread(even), spread(rough) * 0.5);
  EXPECT_NEAR(volumeOf(even), volumeOf(ball), volumeOf(ball) * 0.02);
  const Mesh shrunk = PhMeshModify::smooth(rough, 30, 0.7f, false);
  EXPECT_LT(volumeOf(shrunk), volumeOf(even) * 0.97);

  // A border stays where it is.
  const Mesh plane = PhMeshModify::subdivide(
      PhPrimitiveMesh3d::makePlaneGeometry(2, 2), 3, false);
  const Mesh same = PhMeshModify::smooth(plane, 20, 1.0f, false);
  EXPECT_NEAR(same->localBounds().max.x(), 1.0f, 1e-5f);
  EXPECT_NEAR(same->localBounds().min.z(), -1.0f, 1e-5f);
}

TEST(PhMeshModify, ShadeDrawsRoundAndHardEdges) {
  using Facing = PhMeshModify::Facing;
  // A box is six flat faces, or a ball that bends in the middle of its edges.
  const Mesh box = without(PhPrimitiveMesh3d::makeBoxGeometry(1, 1, 1));
  PhMeshModify::Shading shading;
  const Mesh hard = PhMeshModify::shade(box, 40.0f, Facing::Outward, &shading);
  EXPECT_EQ(shading.hard, 12u) << "not the ones across its faces";
  EXPECT_EQ(shading.turned, 0u);
  EXPECT_GT(worstNormal(hard), 0.9999f);
  const Mesh soft = PhMeshModify::shade(box, 180.0f, Facing::Outward, &shading);
  EXPECT_EQ(shading.hard, 0u);
  // At a corner all three faces count the same, however they are cut in two.
  for (const auto &vertex : soft->vertices())
    EXPECT_GT(vertex.normal.dot(vertex.position.normalized()), 0.9999f);

  // A ball has its normals back, seam and poles too.
  const Mesh ball = PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 32, 16);
  const Mesh round =
      PhMeshModify::shade(without(ball), 40.0f, Facing::Outward, &shading);
  EXPECT_EQ(shading.hard, 0u);
  for (const auto &vertex : round->vertices())
    if (vertex.normal.length() > 0.0f)
      EXPECT_GT(vertex.normal.dot(vertex.position.normalized()), 0.99f);
  EXPECT_EQ(openEdges(round), 0);
  const Mesh facets = PhMeshModify::shade(ball, 0.0f, Facing::Keep);
  EXPECT_GT(worstNormal(facets), 0.999f);
  EXPECT_NEAR(volumeOf(facets), volumeOf(ball), 1e-6);
}

TEST(PhMeshModify, ShadeTurnsWhatIsInsideOut) {
  using Facing = PhMeshModify::Facing;
  const Mesh ball = PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 24, 12);
  const double volume = volumeOf(ball);
  // Every third triangle the other way round.
  const Mesh torn = flipped(ball, 3);
  PhMeshModify::Shading shading;
  PhMeshModify::shade(torn, 40.0f, Facing::Keep, &shading);
  EXPECT_GT(shading.torn, 0u);
  const Mesh out = PhMeshModify::shade(torn, 40.0f, Facing::Outward, &shading);
  EXPECT_EQ(shading.torn, 0u);
  EXPECT_GT(shading.turned, 0u);
  EXPECT_NEAR(volumeOf(out), volume, 1e-6);
  EXPECT_GT(worstNormal(out), 0.95f);
  const Mesh in = PhMeshModify::shade(torn, 40.0f, Facing::Inward);
  EXPECT_NEAR(volumeOf(in), -volume, 1e-6);
  EXPECT_GT(worstNormal(in), 0.95f);

  // All of it inside out is as good as it was, unless told.
  const Mesh inside = flipped(ball, 1);
  EXPECT_NEAR(volumeOf(PhMeshModify::shade(inside, 40.0f, Facing::Keep)),
              -volume, 1e-6);
  EXPECT_NEAR(volumeOf(PhMeshModify::shade(inside, 40.0f, Facing::Outward)),
              volume, 1e-6);

  // A sheet has no outside: it stays on the side its normals are on.
  const Mesh sheet = PhMeshModify::subdivide(
      PhPrimitiveMesh3d::makePlaneGeometry(2, 2), 2, false);
  const PhVector3f side = sheet->vertices()[0].normal;
  for (const auto facing : {Facing::Keep, Facing::Outward, Facing::Inward}) {
    const Mesh made = PhMeshModify::shade(flipped(sheet, 3), 40.0f, facing);
    if (facing == Facing::Keep)
      continue;
    for (const auto &vertex : made->vertices())
      EXPECT_GT(vertex.normal.dot(side), 0.9999f);
    // Nor is a valley a hill from below; half a ball is a dome, though.
    for (const float bend : {-0.1f, 0.1f, -1.0f}) {
      const Mesh bent = PhMeshModify::move(
          PhMeshModify::subdivide(sheet, 2, false), [&](const PhVector3f &at) {
            const float x = at.x(), z = at.z();
            if (bend == -1.0f) // onto a ball of radius 1, open below
              return PhVector3f(x, 1.0f, z).normalized();
            return PhVector3f(x, bend * (x * x + z * z), z);
          });
      const bool turns = bend == -1.0f && facing == Facing::Inward;
      const Mesh kept = PhMeshModify::shade(bent, 40.0f, facing);
      for (const auto &vertex : kept->vertices())
        EXPECT_GT(vertex.normal.y() * (turns ? -1.0f : 1.0f), 0.3f) << bend;
    }
  }
}

TEST(PhMeshModify, MovingTurnsTheNormals) {
  const Mesh box = PhPrimitiveMesh3d::makeBoxGeometry(1, 1, 1);
  const Mesh turned = PhMeshModify::move(box, [](const PhVector3f &at) {
    return PhVector3f(-at.y(), at.x(), at.z() * 3.0f);
  });
  EXPECT_NEAR(volumeOf(turned), 3.0, 1e-5);
  EXPECT_GT(worstNormal(turned), 0.999f) << "and hard edges stay hard";
  const Mesh same =
      PhMeshModify::move(box, [](const PhVector3f &at) { return at; });
  for (uint32_t v = 0; v < box->vertexCount(); ++v)
    EXPECT_LT((same->vertices()[v].normal - box->vertices()[v].normal).length(),
              1e-6f);
}

TEST(PhMeshModify, DisplacingABoxLeavesItClosed) {
  const Mesh box = PhMeshModify::subdivide(
      PhPrimitiveMesh3d::makeBoxGeometry(1, 1, 1), 2, false);
  const Mesh larger =
      PhMeshModify::displace(box, [](const auto &) { return 0.1f; });
  EXPECT_EQ(openEdges(larger), 0);
  EXPECT_GT(volumeOf(larger), 1.4);
  EXPECT_NEAR(larger->localBounds().max.x(), 0.6f, 1e-5f);
}

TEST(PhMeshModify, ABallAloneIsABall) {
  float used = 0.0f;
  Eigen::Matrix4f place = Eigen::Matrix4f::Identity();
  place.topLeftCorner<3, 3>() *= 0.5f;
  place(0, 3) = 2.0f;
  const PhMeshModify::Ball ball{PhMatrix4f(place)};
  for (const float reach : {0.1f, 1.0f, 3.0f}) {
    const Mesh mesh =
        PhMeshModify::metaballs({&ball, 1}, reach, 0.05f, 160, &used);
    EXPECT_FLOAT_EQ(used, 0.05f);
    EXPECT_EQ(openEdges(mesh), 0);
    EXPECT_NEAR(volumeOf(mesh), kSphere, kSphere * 0.02) << reach;
    EXPECT_GT(worstNormal(mesh), 0.95f);
    for (const auto &vertex : mesh->vertices())
      ASSERT_NEAR((vertex.position - PhVector3f(2, 0, 0)).length(), 0.5f,
                  0.001f);
  }
  EXPECT_FALSE(PhMeshModify::metaballs({}, 1.0f, 0.05f)->isValid());
  const Mesh coarse =
      PhMeshModify::metaballs({&ball, 1}, 1.0f, 1e-4f, 20, &used);
  EXPECT_NEAR(used, 0.1f, 0.001f);
  EXPECT_NEAR(volumeOf(coarse), kSphere, kSphere * 0.1);
}

TEST(PhMeshModify, BallsFlowTogetherAndStretch) {
  const auto at = [](float x, float width) {
    Eigen::Matrix4f place = Eigen::Matrix4f::Identity();
    place(0, 0) = width;
    place(1, 1) = place(2, 2) = 0.5f;
    place(0, 3) = x;
    return PhMeshModify::Ball{PhMatrix4f(place)};
  };
  const auto pieces = [](const Mesh &mesh) {
    // How many of them the plane between the two goes through.
    int across = 0;
    for (const auto &vertex : mesh->vertices())
      across += std::abs(vertex.position.x()) < 0.03f ? 1 : 0;
    return across;
  };
  const PhMeshModify::Ball far[] = {at(-1.5f, 0.5f), at(1.5f, 0.5f)};
  const Mesh apart = PhMeshModify::metaballs(far, 1.0f, 0.05f);
  EXPECT_NEAR(volumeOf(apart), 2 * kSphere, kSphere * 0.04);
  EXPECT_EQ(pieces(apart), 0);
  const PhMeshModify::Ball near[] = {at(-0.55f, 0.5f), at(0.55f, 0.5f)};
  const Mesh joined = PhMeshModify::metaballs(near, 1.0f, 0.05f);
  EXPECT_GT(volumeOf(joined), 2 * kSphere) << "though they do not touch";
  EXPECT_GT(pieces(joined), 0);
  EXPECT_EQ(openEdges(joined), 0);
  EXPECT_GT(worstNormal(joined), 0.8f);
  const PhMeshModify::Ball drawn = at(0.0f, 2.0f);
  const Mesh stretched = PhMeshModify::metaballs({&drawn, 1}, 1.0f, 0.05f);
  EXPECT_NEAR(volumeOf(stretched), 4 * kSphere, kSphere * 0.1);
  EXPECT_NEAR(stretched->localBounds().max.x(), 2.0f, 0.03f);
}

TEST(PhMeshModify, SimplifyKeepsAShare) {
  const Mesh ball = PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 64, 32);
  const Mesh half = phSimplifyRenderMesh(ball, 10.0f, 30.0f, 0.5f);
  const double share = double(trianglesIn(half)) / trianglesIn(ball);
  EXPECT_NEAR(share, 0.5, 0.06);
  EXPECT_NEAR(volumeOf(half), kSphere, kSphere * 0.05);
}

TEST(PhNoise, IsSmoothInSpaceAndTime) {
  double most = 0.0, squares = 0.0, step = 0.0;
  const int count = 20000;
  for (int i = 0; i < count; ++i) {
    const double x = i * 0.137, y = i * 0.071, z = i * 0.0531, w = i * 0.0123;
    const double here = PhNoise::smooth(x, y, z, w);
    most = std::max(most, std::abs(here));
    squares += here * here;
    step = std::max(step, std::abs(PhNoise::smooth(x + 0.001, y, z, w) - here));
  }
  EXPECT_LE(most, 1.0);
  EXPECT_GT(most, 0.7);
  EXPECT_GT(std::sqrt(squares / count), 0.15);
  EXPECT_LT(step, 0.006);
  EXPECT_EQ(PhNoise::smooth(3, -4, 5, 6), 0.0);
  EXPECT_NE(PhNoise::smooth(0.3, 0.4, 0.5, 0.6, 1),
            PhNoise::smooth(0.3, 0.4, 0.5, 0.6, 2));
}
