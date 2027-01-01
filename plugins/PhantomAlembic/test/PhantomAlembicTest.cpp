#include <codec/PhCodecs.hpp>
#include <core/PhMesh3d.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhSceneContainer3dResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3dArchive.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMovingMeshComponent3d.hpp>
#include "PhAlembicCodec.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <numbers>
#include <string>
#include <thread>
#include <vector>

#include <Alembic/AbcCoreOgawa/All.h>
#include <Alembic/AbcGeom/All.h>
#include <gtest/gtest.h>

// Files as Alembic writes them, read back.
namespace {

namespace fs = std::filesystem;
using namespace Alembic::AbcGeom;
using Property = Ph3dDecodeChannel::Property;

constexpr double kFrame = 1.0 / 24.0;

struct Points {
  std::vector<V3f> points;
  std::vector<int32_t> indices, counts;
  P3fArraySample places() const { return P3fArraySample(points); }
  Int32ArraySample corners() const { return Int32ArraySample(indices); }
  Int32ArraySample faces() const { return Int32ArraySample(counts); }
  OPolyMeshSchema::Sample sample() const {
    return {places(), corners(), faces()};
  }
};

// Two metres each way, its faces clockwise from outside, as the format has
// them.
Points box() {
  Points box;
  for (int i = 0; i < 8; ++i)
    box.points.emplace_back(i & 1 ? 1.0f : -1.0f, i & 2 ? 1.0f : -1.0f,
                            i & 4 ? 1.0f : -1.0f);
  box.indices = {0, 2, 3, 1, 4, 5, 7, 6, 0, 1, 5, 4,
                 2, 6, 7, 3, 0, 4, 6, 2, 1, 3, 7, 5};
  // Those above go round the other way.
  for (size_t f = 0; f < 6; ++f)
    std::swap(box.indices[f * 4 + 1], box.indices[f * 4 + 3]);
  box.counts.assign(6, 4);
  return box;
}

// One square that faces up, a metre from the middle to each side.
Points square() {
  return {{{-1, 0, -1}, {1, 0, -1}, {1, 0, 1}, {-1, 0, 1}}, {0, 1, 2, 3}, {4}};
}

class PhantomAlembic : public ::testing::Test {
protected:
  PhAlembicCodec codec;
  fs::path folder;

  void SetUp() override {
    const auto *test = ::testing::UnitTest::GetInstance()->current_test_info();
    folder = fs::temp_directory_path() /
             (std::string("PhantomAlembicTest_") + test->name());
    fs::remove_all(folder);
    fs::create_directories(folder);
  }
  void TearDown() override { fs::remove_all(folder); }

  std::string path(const std::string &name = "a.abc") const {
    return (folder / name).string();
  }
  // Of frames from the first at 1/24 s on, as a program with a frame 1 has it.
  static TimeSamplingPtr frames(double first = kFrame) {
    return TimeSamplingPtr(new TimeSampling(kFrame, first));
  }
  OArchive archive(const std::string &writer = "Houdini") const {
    return CreateArchiveWithInfo(Alembic::AbcCoreOgawa::WriteArchive(), path(),
                                 writer, std::string());
  }
  Ph3dDecodeResult read(const Ph3dDecodeParams &params = {}) const {
    Ph3dDecodeResult result;
    EXPECT_TRUE(codec.decode(path(), result, params));
    return result;
  }
  Ph3dDecodeMoment moment(const std::string &key, size_t index) const {
    Ph3dDecodeMoment out;
    std::string error;
    EXPECT_TRUE(codec.decodeMoment(path(), {}, key, index, out, error))
        << error;
    return out;
  }
  // Whether each triangle goes round the way the engine has it for the way its
  // vertices face, and that is away from the middle.
  static void expectOutward(const Ph3dDecodeMesh &mesh) {
    ASSERT_GT(mesh.indices.size(), 0u);
    for (size_t i = 0; i < mesh.indices.size(); i += 3) {
      const auto &a = mesh.vertices[mesh.indices[i]];
      const auto &b = mesh.vertices[mesh.indices[i + 1]];
      const auto &c = mesh.vertices[mesh.indices[i + 2]];
      const Eigen::Vector3f way =
          (b.position - a.position)
              .toEigen()
              .cross((c.position - a.position).toEigen());
      EXPECT_GT(way.dot(a.normal.toEigen()), 0.0f) << i;
      EXPECT_GT(a.normal.toEigen().dot(
                    (a.position + b.position + c.position).toEigen()),
                0.0f)
          << i;
    }
  }
  static const Ph3dDecodeChannel *channel(const Ph3dDecodeResult &result,
                                          int node, Property property) {
    for (const auto &animation : result.animations)
      for (const auto &channel : animation.channels)
        if (channel.node == node && channel.property == property)
          return &channel;
    return nullptr;
  }
};

} // namespace

TEST_F(PhantomAlembic, ReadsAMeshAndWhereItStands) {
  {
    OArchive file = archive();
    OXform place(file.getTop(), "box");
    XformSample at;
    at.setTranslation(V3d(1, 2, 3));
    at.setYRotation(90);
    place.getSchema().set(at);
    OPolyMesh mesh(place, "boxShape");
    const Points points = box();
    mesh.getSchema().set(points.sample());
  }
  const Ph3dDecodeResult model = read();
  // The shape is one with what places it.
  ASSERT_EQ(model.nodes.size(), 1u);
  EXPECT_EQ(model.nodes[0].name, "box");
  EXPECT_LT((model.nodes[0].position - PhVector3f(1, 2, -3)).norm(), 1e-5f);
  const PhVector3f x =
      PhVector3f(model.nodes[0].rotation.toEigen() * Eigen::Vector3f::UnitX());
  EXPECT_LT((x - PhVector3f(0, 0, 1)).norm(), 1e-5f);
  ASSERT_EQ(model.primitives.size(), 1u);
  const Ph3dDecodePrimitive &primitive = model.primitives[0];
  EXPECT_EQ(primitive.key, "/box/boxShape");
  EXPECT_TRUE(primitive.moves.empty());
  // Its edges are sharp, without normals in the file to say so.
  EXPECT_EQ(primitive.mesh.vertices.size(), 24u);
  EXPECT_EQ(primitive.mesh.indices.size(), 36u);
  expectOutward(primitive.mesh);
  EXPECT_TRUE(model.animations.empty());
  ASSERT_EQ(model.materials.size(), 1u);
  EXPECT_TRUE(model.materials[0].doubleSided);
}

TEST_F(PhantomAlembic, TakesTheUnitOfWhoWroteIt) {
  {
    OArchive file = archive("Maya 2025 AbcExport");
    OXform place(file.getTop(), "ns:box");
    XformSample at;
    at.setTranslation(V3d(100, 0, 0));
    place.getSchema().set(at);
    const Points points = box();
    OPolyMesh(place, "ns:boxShape").getSchema().set(points.sample());
  }
  Ph3dDecodeResult model = read();
  EXPECT_NEAR(model.nodes[0].position.x(), 1.0f, 1e-6f);
  EXPECT_NEAR(std::abs(model.primitives[0].mesh.vertices[0].position.x()),
              0.01f, 1e-7f);
  // A key has no colon; a name does.
  EXPECT_EQ(model.primitives[0].key, "/ns_box/ns_boxShape");
  EXPECT_EQ(model.nodes[0].name, "ns:box");
  // Unless it is said otherwise.
  model = read({{"unitScale", PhVariant(1.0)}, {"upAxis", PhVariant("z")}});
  EXPECT_NEAR(model.nodes[0].position.x(), 100.0f, 1e-4f);
  expectOutward(model.primitives[0].mesh);
}

TEST_F(PhantomAlembic, MovesPointByPoint) {
  {
    OArchive file = archive();
    OPolyMesh mesh(file.getTop(), "cloth", frames());
    for (int f = 0; f < 5; ++f) {
      Points points = square();
      for (V3f &point : points.points)
        point.y = float(f);
      points.points[0].y += float(f);
      mesh.getSchema().set(f == 0 ? points.sample()
                                  : OPolyMeshSchema::Sample(points.places()));
    }
  }
  const Ph3dDecodeResult model = read();
  ASSERT_EQ(model.primitives.size(), 1u);
  const Ph3dDecodePrimitive &primitive = model.primitives[0];
  // From its first moment on.
  ASSERT_EQ(primitive.moves.size(), 5u);
  EXPECT_NEAR(primitive.moves[0], 0.0, 1e-9);
  EXPECT_NEAR(primitive.moves[4], 4 * kFrame, 1e-9);
  EXPECT_EQ(primitive.mesh.vertices.size(), 4u);
  EXPECT_LT((primitive.mesh.vertices[0].normal - PhVector3f(0, 1, 0)).norm(),
            1e-5f);

  const Ph3dDecodeMoment third = moment(primitive.key, 2);
  ASSERT_EQ(third.positions.size(), 4u);
  ASSERT_EQ(third.normals.size(), 4u);
  for (size_t v = 0; v < 4; ++v) {
    const PhVector3f &first = primitive.mesh.vertices[v].position;
    EXPECT_FLOAT_EQ(third.positions[v].x(), first.x());
    EXPECT_FLOAT_EQ(third.positions[v].z(), first.z());
    const bool isLifted = first.x() < 0.0f && first.z() > 0.0f;
    EXPECT_FLOAT_EQ(third.positions[v].y(), isLifted ? 4.0f : 2.0f);
  }
  // It faces another way now.
  EXPECT_GT(third.normals[0].x(), 0.1f);
  // The first is as the mesh is.
  const Ph3dDecodeMoment first = moment(primitive.key, 0);
  for (size_t v = 0; v < 4; ++v)
    EXPECT_LT((first.positions[v] - primitive.mesh.vertices[v].position).norm(),
              1e-6f);
}

// Where the file says how the corners face, those that face alike share a
// vertex, also when they part only later.
TEST_F(PhantomAlembic, TakesTheNormalsOfTheFile) {
  // Two squares side by side, that fold.
  Points points{
      {{-1, 0, 0}, {0, 0, 0}, {1, 0, 0}, {-1, 0, 1}, {0, 0, 1}, {1, 0, 1}},
      {0, 1, 4, 3, 1, 2, 5, 4},
      {4, 4}};
  {
    OArchive file = archive();
    OPolyMesh mesh(file.getTop(), "book", frames());
    for (int f = 0; f < 3; ++f) {
      std::vector<N3f> normals(8, N3f(0, 1, 0));
      for (int c = 4; c < 8 && f > 0; ++c)
        normals[c] = N3f(1, 0, 0);
      mesh.getSchema().set(
          {points.places(), points.corners(), points.faces(),
           OV2fGeomParam::Sample(),
           ON3fGeomParam::Sample(N3fArraySample(normals), kFacevaryingScope)});
    }
  }
  const Ph3dDecodeResult model = read();
  const Ph3dDecodePrimitive &primitive = model.primitives[0];
  EXPECT_EQ(primitive.mesh.vertices.size(), 8u);
  const Ph3dDecodeMoment later = moment(primitive.key, 1);
  EXPECT_EQ(std::ranges::count_if(later.normals,
                                  [](const auto &n) { return n.x() > 0.99f; }),
            4);
}

TEST_F(PhantomAlembic, ReadsTheUvsAndTheColours) {
  const Points points = square();
  {
    OArchive file = archive();
    OPolyMesh mesh(file.getTop(), "card");
    const std::vector<V2f> uvs{{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    mesh.getSchema().set(
        {points.places(), points.corners(), points.faces(),
         OV2fGeomParam::Sample(V2fArraySample(uvs), kFacevaryingScope)});
    OC3fGeomParam color(mesh.getSchema().getArbGeomParams(), "Cd", false,
                        kVertexScope, 1);
    const std::vector<C3f> colors{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {1, 1, 1}};
    color.set({C3fArraySample(colors), kVertexScope});
  }
  const Ph3dDecodeResult model = read();
  const auto &vertices = model.primitives[0].mesh.vertices;
  ASSERT_EQ(vertices.size(), 4u);
  for (const auto &vertex : vertices)
    if (vertex.position.x() < 0.0f && vertex.position.z() > 0.0f) {
      // The first point; the bottom left of the picture.
      EXPECT_FLOAT_EQ(vertex.texCoord.x(), 0.0f);
      EXPECT_FLOAT_EQ(vertex.texCoord.y(), 1.0f);
      EXPECT_FLOAT_EQ(vertex.color.r, 1.0f);
      EXPECT_FLOAT_EQ(vertex.color.g, 0.0f);
    }
}

// A liquid: nothing at first, then one shape and another.
TEST_F(PhantomAlembic, IsAnotherMeshAtEachMoment) {
  {
    OArchive file = archive();
    OPolyMesh mesh(file.getTop(), "water", frames());
    const Points none, one = square(), other = box();
    for (const Points *points : {&none, &one, &other})
      mesh.getSchema().set(points->sample());
  }
  const Ph3dDecodeResult model = read();
  ASSERT_EQ(model.primitives.size(), 1u);
  const Ph3dDecodePrimitive &primitive = model.primitives[0];
  EXPECT_EQ(primitive.moves.size(), 3u);
  EXPECT_TRUE(primitive.mesh.vertices.empty());
  const Ph3dDecodeMoment one = moment(primitive.key, 1);
  EXPECT_TRUE(one.positions.empty());
  EXPECT_EQ(one.mesh.vertices.size(), 4u);
  const Ph3dDecodeMoment other = moment(primitive.key, 2);
  EXPECT_EQ(other.mesh.indices.size(), 36u);
  expectOutward(other.mesh);
}

// The sets of its faces are parts with a material each, those of one name the
// same.
TEST_F(PhantomAlembic, KeepsTheSetsOfFacesApart) {
  {
    OArchive file = archive();
    const Points points = box();
    for (const char *name : {"a", "b"}) {
      OPolyMesh mesh(file.getTop(), name);
      mesh.getSchema().set(points.sample());
      const std::vector<int32_t> first{0, 1};
      OFaceSet set = mesh.getSchema().createFaceSet("Red");
      set.getSchema().set(OFaceSetSchema::Sample(Int32ArraySample(first)));
    }
  }
  const Ph3dDecodeResult model = read();
  ASSERT_EQ(model.primitives.size(), 4u);
  EXPECT_EQ(model.primitives[0].mesh.indices.size(), 12u);
  EXPECT_EQ(model.primitives[1].mesh.indices.size(), 24u);
  EXPECT_EQ(model.primitives[0].key, "/a/Red");
  ASSERT_EQ(model.materials.size(), 3u);
  EXPECT_EQ(model.materials[model.primitives[0].material].name, "Red");
  EXPECT_EQ(model.primitives[0].material, model.primitives[2].material);
  EXPECT_NE(model.primitives[1].material, model.primitives[3].material);
  ASSERT_EQ(model.nodes.size(), 2u);
  EXPECT_EQ(model.nodes[1].primitives, (std::vector<int>{2, 3}));
}

// A chain that turns, whose clip begins with the file.
TEST_F(PhantomAlembic, TurnsWhatTheFileTurns) {
  {
    OArchive file = archive();
    const uint32_t when = file.addTimeSampling(*frames(1.0));
    OXform arm(file.getTop(), "arm", when);
    OXform hand(arm, "hand");
    XformSample still;
    still.setTranslation(V3d(0, 1, 0));
    hand.getSchema().set(still);
    for (int f = 0; f < 25; ++f) {
      XformSample at;
      at.setTranslation(V3d(f * 0.1, 0, 0));
      at.setZRotation(f * 3.6);
      arm.getSchema().set(at);
    }
    const Points points = box();
    OPolyMesh(hand, "glove").getSchema().set(points.sample());
    OXform apart(hand, "apart");
    still.setInheritsXforms(false);
    apart.getSchema().set(still);
  }
  const Ph3dDecodeResult model = read();
  ASSERT_EQ(model.nodes.size(), 4u);
  EXPECT_EQ(model.nodes[1].parent, 0);
  EXPECT_EQ(model.nodes[2].name, "glove");
  EXPECT_EQ(model.nodes[3].parent, -1) << "it does not go with the hand";
  ASSERT_EQ(model.animations.size(), 1u);
  EXPECT_EQ(model.animations[0].name, "a");
  const auto *slides = channel(model, 0, Property::Position);
  ASSERT_NE(slides, nullptr);
  // Straight: its two ends say it all.
  ASSERT_EQ(slides->times.size(), 2u);
  EXPECT_NEAR(slides->times[0], 0.0f, 1e-6f);
  EXPECT_NEAR(slides->times[1], 1.0f, 1e-6f);
  EXPECT_NEAR(slides->values[3], 2.4f, 1e-5f);
  ASSERT_NE(channel(model, 0, Property::Rotation), nullptr);
  EXPECT_EQ(channel(model, 1, Property::Position), nullptr);
}

TEST_F(PhantomAlembic, ReadsACameraThatZooms) {
  {
    OArchive file = archive();
    const uint32_t when = file.addTimeSampling(*frames(0.0));
    OXform place(file.getTop(), "cam");
    XformSample at;
    at.setTranslation(V3d(0, 0, 5));
    place.getSchema().set(at);
    OCamera camera(place, "camShape", when);
    for (const double length : {50.0, 100.0}) {
      CameraSample sample;
      sample.setFocalLength(length);
      sample.setHorizontalAperture(3.6);
      sample.setVerticalAperture(2.4);
      sample.setHorizontalFilmOffset(0.18);
      sample.setNearClippingPlane(0.5);
      sample.setFarClippingPlane(50.0);
      camera.getSchema().set(sample);
    }
  }
  const Ph3dDecodeResult model = read();
  ASSERT_EQ(model.nodes.size(), 1u);
  ASSERT_EQ(model.cameras.size(), 1u);
  EXPECT_EQ(model.nodes[0].camera, 0);
  const Ph3dDecodeCamera &camera = model.cameras[0];
  const auto angle = [](double length) {
    return float(2.0 * std::atan(12.0 / length) * 180.0 / std::numbers::pi);
  };
  EXPECT_NEAR(camera.fieldOfView, angle(50.0), 1e-3f);
  EXPECT_NEAR(camera.aspectRatio, 1.5f, 1e-5f);
  EXPECT_NEAR(camera.lensShift.x(), 0.1f, 1e-5f);
  EXPECT_NEAR(camera.nearPlane, 0.5f, 1e-5f);
  const auto *zooms = channel(model, 0, Property::FieldOfView);
  ASSERT_NE(zooms, nullptr);
  EXPECT_NEAR(zooms->values.back(), angle(100.0), 1e-3f);
}

TEST_F(PhantomAlembic, ReadsCurvesAsLines) {
  {
    OArchive file = archive();
    OCurves curves(file.getTop(), "hair", frames());
    for (int f = 0; f < 2; ++f) {
      const std::vector<V3f> points{
          {0, 0, 0}, {0, 1, 0}, {0, 2, float(f)}, {1, 0, 0}, {1, 1, 0}};
      const std::vector<int32_t> counts{3, 2};
      curves.getSchema().set({P3fArraySample(points), Int32ArraySample(counts),
                              kLinear, kNonPeriodic});
    }
  }
  const Ph3dDecodeResult model = read();
  ASSERT_EQ(model.primitives.size(), 1u);
  const Ph3dDecodeMesh &mesh = model.primitives[0].mesh;
  EXPECT_EQ(mesh.topology, Ph3dDecodeTopology::Lines);
  EXPECT_EQ(mesh.indices, (std::vector<uint32_t>{0, 1, 1, 2, 3, 4}));
  const Ph3dDecodeMoment later = moment(model.primitives[0].key, 1);
  ASSERT_EQ(later.positions.size(), 5u);
  EXPECT_FLOAT_EQ(later.positions[2].z(), -1.0f);
}

TEST_F(PhantomAlembic, RoundsACage) {
  {
    OArchive file = archive();
    const Points points = box();
    OSubD cage(file.getTop(), "cage");
    cage.getSchema().set({points.places(), points.corners(), points.faces()});
  }
  const Ph3dDecodeResult model = read();
  ASSERT_EQ(model.primitives.size(), 1u);
  EXPECT_EQ(model.primitives[0].mesh.vertices.size(), 8u);
  expectOutward(model.primitives[0].mesh);
}

TEST_F(PhantomAlembic, SharesWhatIsThereTwiceAndLeavesOutWhatIsHidden) {
  {
    OArchive file = archive();
    const Points points = box();
    OXform first(file.getTop(), "first");
    OPolyMesh mesh(first, "shape");
    mesh.getSchema().set(points.sample());
    OXform second(file.getTop(), "second");
    second.addChildInstance(mesh, "again");
    OXform hidden(file.getTop(), "hidden");
    CreateVisibilityProperty(hidden, 0).set(int8_t(kVisibilityHidden));
    OPolyMesh(hidden, "shape").getSchema().set(points.sample());
    OPoints(file.getTop(), "sparks");
  }
  const Ph3dDecodeResult model = read();
  ASSERT_EQ(model.nodes.size(), 2u);
  EXPECT_EQ(model.primitives.size(), 1u);
  EXPECT_EQ(model.nodes[0].primitives, model.nodes[1].primitives);
}

TEST_F(PhantomAlembic, RefusesWhatIsTornOrSomethingElse) {
  std::ofstream(path(), std::ios::binary) << "Ogawa, or so it says";
  Ph3dDecodeResult model;
  EXPECT_FALSE(codec.decode(path(), model));
  EXPECT_FALSE(codec.decode(path("none.abc"), model));
  {
    OArchive file = archive();
    Points points = square();
    points.indices[2] = 400;
    OPolyMesh(file.getTop(), "bad").getSchema().set(points.sample());
  }
  EXPECT_FALSE(codec.decode(path(), model));
}

// Every length a file can be cut to.
TEST_F(PhantomAlembic, StandsAFileThatWasCutShort) {
  {
    OArchive file = archive();
    OPolyMesh mesh(file.getTop(), "cloth", frames());
    const Points points = box();
    for (int f = 0; f < 3; ++f)
      mesh.getSchema().set(points.sample());
  }
  const auto whole = fs::file_size(path());
  for (auto size = whole; size > 16;
       size -= std::max<uintmax_t>(size / 40, 1)) {
    fs::resize_file(path(), size);
    Ph3dDecodeResult model;
    codec.decode(path(), model);
  }
}

// Written again while it plays.
TEST_F(PhantomAlembic, ReadsTheFileAgainWhenItChanged) {
  const auto write = [&](float height) {
    OArchive file = archive();
    OPolyMesh mesh(file.getTop(), "cloth", frames());
    for (int f = 0; f < 2; ++f) {
      Points points = square();
      for (V3f &point : points.points)
        point.y = height * float(f);
      mesh.getSchema().set(points.sample());
    }
  };
  write(1.0f);
  const std::string key = read().primitives[0].key;
  EXPECT_FLOAT_EQ(moment(key, 1).positions[0].y(), 1.0f);
  write(5.0f);
  fs::last_write_time(path(),
                      fs::last_write_time(path()) + std::chrono::seconds(2));
  EXPECT_FLOAT_EQ(moment(key, 1).positions[0].y(), 5.0f);
  Ph3dDecodeMoment out;
  std::string error;
  EXPECT_FALSE(codec.decodeMoment(path(), {}, "/other", 0, out, error));
  EXPECT_FALSE(error.empty());
  EXPECT_FALSE(codec.decodeMoment(path(), {}, key, 9, out, error));
}

// An asset that was read can be renamed, deleted and written anew.
TEST_F(PhantomAlembic, LetsGoOfTheFileThoughItMayReadMoreOfIt) {
  const auto write = [&](float height) {
    OArchive file = archive();
    OPolyMesh mesh(file.getTop(), "cloth", frames());
    for (int f = 0; f < 2; ++f) {
      Points points = square();
      for (V3f &point : points.points)
        point.y = height * float(f);
      mesh.getSchema().set(points.sample());
    }
  };
  write(1.0f);
  const std::string key = read().primitives[0].key;
  EXPECT_FLOAT_EQ(moment(key, 1).positions[0].y(), 1.0f);
  std::error_code error;
  fs::rename(path(), path("b.abc"), error);
  EXPECT_FALSE(error) << error.message();
  write(5.0f);
  fs::last_write_time(path(),
                      fs::last_write_time(path()) + std::chrono::seconds(2));
  EXPECT_FLOAT_EQ(moment(key, 1).positions[0].y(), 5.0f);
  EXPECT_TRUE(fs::remove(path(), error)) << error.message();
  EXPECT_FALSE(fs::exists(path()));
}

// From the file to what is drawn.
TEST_F(PhantomAlembic, PlaysInAScene) {
  {
    OArchive file = archive();
    OPolyMesh mesh(file.getTop(), "cloth", frames());
    for (int f = 0; f < 25; ++f) {
      Points points = square();
      for (V3f &point : points.points)
        point.y = float(f);
      mesh.getSchema().set(points.sample());
    }
  }
  PhSceneContainer3dResource model;
  ASSERT_TRUE(model.loadFromFile(path()));
  ASSERT_EQ(model.animations().size(), 1u);
  const auto root = PhScene3dArchive::instantiateContainer(model);
  ASSERT_NE(root, nullptr);
  PhNode3d *cloth = root->getComponent<PhMovingMeshComponent3d>()
                        ? root.get()
                        : root->findByPath("cloth");
  ASSERT_NE(cloth, nullptr);
  auto *moving = cloth->getComponent<PhMovingMeshComponent3d>();
  ASSERT_NE(moving, nullptr);
  EXPECT_NEAR(moving->duration(), 1.0, 1e-9);
  moving->setTime(10.5 * kFrame);
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  do
    moving->move();
  while (moving->hasLiveContent() && std::chrono::steady_clock::now() < end);
  const auto drawn =
      cloth->getComponent<PhMeshComponent3d>()->drawnMesh()->mesh();
  EXPECT_NEAR(drawn->vertices()[0].position.y(), 10.5f, 1e-4f);
}
