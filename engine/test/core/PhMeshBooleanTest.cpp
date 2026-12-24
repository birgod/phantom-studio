#include <core/PhMesh3d.hpp>
#include <core/PhMeshBoolean.hpp>
#include <core/PhPrimitiveMesh3d.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <numbers>
#include <tuple>
#include <vector>

#include <Eigen/Geometry>
#include <gtest/gtest.h>

// Meshes as solids: what is left holds as much as the arithmetic says, is
// closed, and looks as the surfaces it is made of did.
namespace {

using Mesh = PhMeshBoolean::Mesh;
using PhMeshBoolean::Operand;
using PhMeshBoolean::Operation;
using PhMeshBoolean::Solid;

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

// How far a normal is off the triangles it is drawn on, at worst, as a cosine;
// but for slivers nobody sees, which have no way to face.
float worstNormal(const Mesh &mesh) {
  float worst = 1.0f;
  const uint32_t *index = indicesOf(mesh);
  for (uint32_t i = 0; i + 2 < mesh->indexCount(); i += 3) {
    const auto &a = mesh->vertices()[index[i]],
               &b = mesh->vertices()[index[i + 1]],
               &c = mesh->vertices()[index[i + 2]];
    const PhVector3f cross =
        (b.position - a.position).cross(c.position - a.position);
    if (cross.length() < 1e-6f)
      continue;
    for (const auto *v : {&a, &b, &c})
      worst = std::min(worst, cross.normalized().dot(v->normal));
  }
  return worst;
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

Mesh box(float size = 1.0f) {
  return PhPrimitiveMesh3d::makeBoxGeometry(size, size, size);
}

// The first where it is, the second at `place`.
Mesh both(const Mesh &first, const Mesh &second, const PhMatrix4f &place,
          Operation operation, uint32_t slots = 0) {
  const Solid a(first), b(second);
  EXPECT_TRUE(a.isSolid());
  EXPECT_TRUE(b.isSolid());
  const Operand operands[] = {{.solid = &a},
                              {.solid = &b, .place = place, .slots = slots}};
  return PhMeshBoolean::combine(operands, operation);
}

// The same with every triangle, and every normal if `normals`, the other way.
Mesh turned(const Mesh &mesh, bool normals) {
  std::vector<PhMesh3d::Vertex> vertices(mesh->vertices().begin(),
                                         mesh->vertices().end());
  if (normals)
    for (auto &vertex : vertices)
      vertex.normal = vertex.normal * -1.0f;
  std::vector<uint32_t> index(indicesOf(mesh),
                              indicesOf(mesh) + mesh->indexCount());
  for (size_t i = 0; i + 2 < index.size(); i += 3)
    std::swap(index[i + 1], index[i + 2]);
  auto out = std::make_shared<PhMesh3d>();
  out->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(PhMesh3d::Vertex)),
      static_cast<uint32_t>(vertices.size()));
  out->setIndexData(PhByteArray(reinterpret_cast<const uint8_t *>(index.data()),
                                index.size() * sizeof(uint32_t)),
                    static_cast<uint32_t>(index.size()));
  return out;
}

} // namespace

TEST(PhMeshBoolean, TwoBoxesHoldWhatTheySay) {
  // An eighth of each is in the other.
  const PhMatrix4f place = movedBy(0.5f, 0.5f, 0.5f);
  for (const auto &[operation, volume] :
       {std::pair{Operation::Union, 1.875},
        std::pair{Operation::Subtract, 0.875},
        std::pair{Operation::Intersect, 0.125}}) {
    SCOPED_TRACE(static_cast<int>(operation));
    const Mesh made = both(box(), box(), place, operation);
    EXPECT_NEAR(volumeOf(made), volume, 1e-5);
    EXPECT_EQ(openEdges(made), 0);
    EXPECT_GT(worstNormal(made), 0.999f);
    EXPECT_EQ(made->subMeshes().size(), 1u);
  }
}

// Sides in one plane leave no skin between them, and no crack.
TEST(PhMeshBoolean, SidesInOnePlaneAreOne) {
  const Mesh next = both(box(), box(), movedBy(1, 0, 0), Operation::Union);
  EXPECT_NEAR(volumeOf(next), 2.0, 1e-5);
  EXPECT_EQ(openEdges(next), 0);
  const Mesh notch =
      both(box(), box(), movedBy(0.5f, 0, 0), Operation::Subtract);
  EXPECT_NEAR(volumeOf(notch), 0.5, 1e-5);
  EXPECT_NEAR(notch->localBounds().max.x(), 0.0f, 1e-5f);
  EXPECT_FALSE(
      both(box(), box(), movedBy(0, 0, 0), Operation::Subtract)->isValid());
  EXPECT_FALSE(
      both(box(), box(), movedBy(3, 0, 0), Operation::Intersect)->isValid());
}

// The cut has the cutter's materials, and faces out of what is left. A round
// surface stays round: its normals are the ones it had.
TEST(PhMeshBoolean, ACutLooksAsTheCutterDid) {
  const Mesh ball = PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 64, 32);
  const Mesh made =
      both(box(), ball, movedBy(0, 0.5f, 0), Operation::Subtract, 1);
  EXPECT_NEAR(volumeOf(made), 1.0 - volumeOf(ball) / 2.0, 1e-4);
  EXPECT_EQ(openEdges(made), 0);
  EXPECT_GT(worstNormal(made), 0.99f);
  ASSERT_EQ(made->subMeshes().size(), 2u);
  EXPECT_EQ(made->subMeshes()[0].materialSlotIndex, 0u);
  const auto &inside = made->subMeshes()[1];
  EXPECT_EQ(inside.materialSlotIndex, 1u);
  const PhVector3f middle(0.0f, 0.5f, 0.0f);
  for (uint32_t i = 0; i < inside.indexCount; ++i) {
    const auto &vertex =
        made->vertices()[indicesOf(made)[inside.firstIndex + i]];
    const PhVector3f way = middle - vertex.position;
    EXPECT_NEAR(way.length(), 0.5f, 0.01f);
    EXPECT_GT(way.normalized().dot(vertex.normal), 0.995f);
  }
}

TEST(PhMeshBoolean, ThePictureAndTheColorStayWhereTheyWere) {
  Mesh plain = box();
  std::vector<PhMesh3d::Vertex> vertices(plain->vertices().begin(),
                                         plain->vertices().end());
  for (auto &vertex : vertices) {
    vertex.color = PhColor(vertex.position.x() + 0.5f, 0.0f, 1.0f, 1.0f);
    vertex.texCoord =
        PhVector2f(vertex.position.x() * 3.0f, vertex.position.y());
  }
  plain->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(PhMesh3d::Vertex)),
      static_cast<uint32_t>(vertices.size()));
  const Mesh made =
      both(plain, box(), movedBy(0.6f, 0.6f, 0.6f), Operation::Subtract, 1);
  const auto &own = made->subMeshes()[0];
  for (uint32_t i = 0; i < own.indexCount; ++i) {
    const auto &vertex = made->vertices()[indicesOf(made)[own.firstIndex + i]];
    EXPECT_NEAR(vertex.texCoord.x(), vertex.position.x() * 3.0f, 1e-4f);
    EXPECT_NEAR(vertex.texCoord.y(), vertex.position.y(), 1e-4f);
    EXPECT_NEAR(vertex.color.r, vertex.position.x() + 0.5f, 1e-4f);
  }
}

TEST(PhMeshBoolean, ACutterMayBeTurnedStretchedAndMirrored) {
  const Mesh rod = PhPrimitiveMesh3d::makeCylinderGeometry(0.2f, 1.0f, 48);
  Eigen::Matrix4f place = Eigen::Matrix4f::Identity();
  place.topLeftCorner<3, 3>() =
      Eigen::AngleAxisf(0.7f, Eigen::Vector3f(1, 2, 3).normalized())
          .toRotationMatrix() *
      Eigen::Vector3f(-1.0f, 3.0f, 0.5f).asDiagonal();
  const Mesh cut = both(box(), rod, PhMatrix4f(place), Operation::Subtract);
  const Mesh core = both(box(), rod, PhMatrix4f(place), Operation::Intersect);
  EXPECT_NEAR(volumeOf(cut) + volumeOf(core), 1.0, 1e-4);
  EXPECT_GT(volumeOf(core), 0.05);
  for (const Mesh &made : {cut, core}) {
    EXPECT_EQ(openEdges(made), 0);
    EXPECT_GT(worstNormal(made), 0.95f);
  }
  // Scaled to nothing it cuts nothing, and has nothing in common.
  const PhMatrix4f flat = movedBy(0, 0, 0, 0.0f);
  EXPECT_NEAR(volumeOf(both(box(), rod, flat, Operation::Subtract)), 1.0, 1e-5);
  EXPECT_FALSE(both(box(), rod, flat, Operation::Intersect)->isValid());
}

// A box with its lid off is a box; a sheet is no solid, nor is what faces out
// in one place and in in another.
TEST(PhMeshBoolean, HolesAreClosedAndSheetsLeftOut) {
  const Solid open(
      without(box(), [](const PhVector3f &at) { return at.y() > 0.49f; }));
  EXPECT_TRUE(open.isSolid());
  EXPECT_EQ(open.holes(), 1);
  const Solid whole(box());
  EXPECT_EQ(whole.holes(), 0);
  const Solid sheet(PhPrimitiveMesh3d::makePlaneGeometry(1, 1));
  EXPECT_FALSE(sheet.isSolid());
  Mesh torn = box();
  std::vector<uint32_t> index(indicesOf(torn), indicesOf(torn) + 36);
  std::swap(index[0], index[1]);
  torn->setIndexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(index.data()),
                  index.size() * sizeof(uint32_t)),
      36);
  EXPECT_FALSE(Solid(torn).isSolid());
  EXPECT_FALSE(Solid(nullptr).isSolid());
  EXPECT_FALSE(Solid(std::make_shared<PhMesh3d>()).isSolid());

  const PhMatrix4f place = movedBy(0.5f, 0, 0);
  const Operand operands[] = {
      {.solid = &open}, {.solid = &sheet}, {.solid = &whole, .place = place}};
  EXPECT_NEAR(volumeOf(PhMeshBoolean::combine(operands, Operation::Subtract)),
              0.5, 1e-5);
  const Operand none[] = {{.solid = &sheet}, {.solid = &whole}};
  EXPECT_FALSE(PhMeshBoolean::combine(none, Operation::Subtract)->isValid());
  EXPECT_FALSE(PhMeshBoolean::combine({}, Operation::Union)->isValid());
}

// Triangles that go round the wrong way are turned; a room, which faces in on
// purpose, still does with a door in it.
TEST(PhMeshBoolean, WhatFacesInIsARoom) {
  const PhMatrix4f place = movedBy(0.5f, 0, 0);
  const Mesh wrong =
      both(turned(box(), false), box(), place, Operation::Subtract);
  EXPECT_NEAR(volumeOf(wrong), 0.5, 1e-5);
  EXPECT_GT(worstNormal(wrong), 0.999f);
  const Mesh room =
      both(turned(box(), true), box(0.5f), place, Operation::Union);
  EXPECT_NEAR(volumeOf(room), -1.0625, 1e-5);
  EXPECT_GT(worstNormal(room), 0.999f);
}

// Many at once, going through one another.
TEST(PhMeshBoolean, ManyAreOne) {
  const Solid whole(box());
  const Solid ball(PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 24, 12));
  std::vector<Operand> operands{{.solid = &whole}};
  for (int i = 0; i < 27; ++i)
    operands.push_back({.solid = &ball,
                        .place = movedBy(float(i % 3 - 1) * 0.35f,
                                         float(i / 3 % 3 - 1) * 0.35f,
                                         float(i / 9 - 1) * 0.35f, 0.4f)});
  const Mesh cheese = PhMeshBoolean::combine(operands, Operation::Subtract);
  const Mesh rest =
      PhMeshBoolean::combine(std::span(operands).subspan(1), Operation::Union);
  EXPECT_EQ(openEdges(cheese), 0);
  EXPECT_LT(volumeOf(cheese), 0.7);
  EXPECT_GT(volumeOf(cheese), 0.2);
  EXPECT_GT(volumeOf(rest), 0.5);
  EXPECT_GT(worstNormal(cheese), 0.8f);
}
