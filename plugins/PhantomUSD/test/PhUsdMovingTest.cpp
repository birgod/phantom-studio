#include <animation/PhAnimationPlayer.hpp>
#include <core/PhMesh3d.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhSceneContainer3dResource.hpp>
#include <resource/animation/PhAnimationClipResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3dArchive.hpp>
#include <scene/3d/components/PhAnimationComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMovingMeshComponent3d.hpp>
#include "PhUsdCodec.hpp"
#include "PhUsdTestFiles.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>
#include <pxr/usd/usd/stage.h>

// Meshes of a USD file whose points, or whose very faces, move by themselves.

namespace {

std::string stage(const std::string &more = {}, const std::string &up = "Y",
                  const std::string &unit = "1") {
  return "(\n    metersPerUnit = " + unit + "\n    upAxis = \"" + up +
         "\"\n    " + more + "\n)\n";
}
const std::string kTenASecond = "timeCodesPerSecond = 10";
const std::string kTenFrames =
    "startTimeCode = 1\n    endTimeCode = 11\n    timeCodesPerSecond = 10";

// Two squares side by side in the floor, the right one of which is folded up
// by the sixth frame and is gone to the left by the last.
const std::string kSheet = R"(
def Mesh "Sheet"
{
    uniform token subdivisionScheme = "none"
    int[] faceVertexCounts = [4, 4]
    int[] faceVertexIndices = [0, 3, 4, 1, 1, 4, 5, 2]
    point3f[] points.timeSamples = {
        1: [(0, 0, 0), (1, 0, 0), (2, 0, 0), (0, 0, -1), (1, 0, -1), (2, 0, -1)],
        6: [(0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 0, -1), (1, 0, -1), (1, 1, -1)],
        11: [(0, 0, 0), (1, 0, 0), (0, 1, 0), (0, 0, -1), (1, 0, -1), (0, 1, -1)],
    }
}
)";

class PhUsdMoving : public ::testing::Test {
protected:
  PhUsdTestFiles files;
  PhUsdCodec codec;
  Ph3dDecodeResult result;
  std::string path;

  void read(const std::string &text, const Ph3dDecodeParams &params = {}) {
    path = files.usda("a.usda", text);
    result = {};
    ASSERT_TRUE(codec.decode(path, result, params));
  }
  const Ph3dDecodePrimitive *primitive(const std::string &key) const {
    const auto found =
        std::ranges::find(result.primitives, key, &Ph3dDecodePrimitive::key);
    return found == result.primitives.end() ? nullptr : &*found;
  }
  Ph3dDecodeMoment moment(const std::string &key, size_t index,
                          const Ph3dDecodeParams &params = {}) const {
    Ph3dDecodeMoment moment;
    std::string error;
    EXPECT_TRUE(codec.decodeMoment(path, params, key, index, moment, error))
        << error;
    return moment;
  }
};

void expectNear(const PhVector3f &a, const PhVector3f &b, float by = 1e-4f) {
  EXPECT_LT((a - b).norm(), by)
      << a.x() << " " << a.y() << " " << a.z() << " for " << b.x() << " "
      << b.y() << " " << b.z();
}

// Each triangle faces the way its corners say, seen in the engine's frame.
void expectFacing(const std::vector<PhVector3f> &positions,
                  const std::vector<PhVector3f> &normals,
                  const std::vector<uint32_t> &indices) {
  ASSERT_EQ(positions.size(), normals.size());
  for (size_t i = 0; i + 2 < indices.size(); i += 3) {
    const Eigen::Vector3f a = positions[indices[i]].toEigen();
    const Eigen::Vector3f b = positions[indices[i + 1]].toEigen();
    const Eigen::Vector3f c = positions[indices[i + 2]].toEigen();
    const Eigen::Vector3f way = (b - a).cross(c - a).normalized();
    for (int k = 0; k < 3; ++k)
      EXPECT_NEAR(std::abs(way.dot(normals[indices[i + k]].toEigen())), 1.0f,
                  1e-4f);
  }
}

} // namespace

TEST_F(PhUsdMoving, GoesPointByPoint) {
  read(stage(kTenFrames) + kSheet);
  const Ph3dDecodePrimitive *sheet = primitive("Sheet");
  ASSERT_NE(sheet, nullptr);
  ASSERT_EQ(sheet->moves.size(), 3u);
  EXPECT_NEAR(sheet->moves[0], 0.0, 1e-9);
  EXPECT_NEAR(sheet->moves[1], 0.5, 1e-9);
  EXPECT_NEAR(sheet->moves[2], 1.0, 1e-9);

  const auto &mesh = sheet->mesh;
  // In the floor both squares face up, but they part later: none shares a
  // corner with the other.
  ASSERT_EQ(mesh.vertices.size(), 8u);
  for (size_t i = 0; i < 3; ++i) {
    const Ph3dDecodeMoment now = moment("Sheet", i);
    ASSERT_EQ(now.positions.size(), 8u);
    EXPECT_TRUE(now.mesh.vertices.empty());
    expectFacing(now.positions, now.normals, mesh.indices);
    if (i == 0)
      for (size_t v = 0; v < 8; ++v) {
        expectNear(now.positions[v], mesh.vertices[v].position);
        expectNear(now.normals[v], mesh.vertices[v].normal);
      }
  }
  // The far right corner, which the engine has a metre further in.
  const auto right = std::ranges::find_if(mesh.vertices, [](const auto &v) {
    return v.position.x() > 1.5f && v.position.z() > 0.5f;
  });
  ASSERT_NE(right, mesh.vertices.end());
  const auto at = static_cast<size_t>(right - mesh.vertices.begin());
  expectNear(moment("Sheet", 1).positions[at], PhVector3f(1, 1, 1));
  expectNear(moment("Sheet", 2).positions[at], PhVector3f(0, 1, 1));

  Ph3dDecodeMoment none;
  std::string error;
  EXPECT_FALSE(codec.decodeMoment(path, {}, "Sheet", 3, none, error));
  EXPECT_FALSE(error.empty());
  EXPECT_FALSE(codec.decodeMoment(path, {}, "Other", 0, none, error));
}

TEST_F(PhUsdMoving, IsInTheEnginesFrame) {
  // Up along Z, in centimetres.
  read(stage(kTenASecond, "Z", "0.01") + R"(
def Mesh "Kite"
{
    int[] faceVertexCounts = [3]
    int[] faceVertexIndices = [0, 1, 2]
    normal3f[] normals.timeSamples = {
        10: [(0, 0, 1), (0, 0, 1), (0, 0, 1)],
        20: [(0, 1, 0), (0, 1, 0), (0, 1, 0)],
    }
    point3f[] points.timeSamples = {
        10: [(0, 0, 0), (100, 0, 0), (0, 100, 0)],
        20: [(0, 0, 50), (100, 0, 50), (0, 100, 50)],
    }
}
)");
  const Ph3dDecodePrimitive *kite = primitive("Kite");
  ASSERT_NE(kite, nullptr);
  // Without a range it begins with the first that is said.
  ASSERT_EQ(kite->moves.size(), 2u);
  EXPECT_NEAR(kite->moves[0], 0.0, 1e-9);
  EXPECT_NEAR(kite->moves[1], 1.0, 1e-9);
  const Ph3dDecodeMoment later = moment("Kite", 1);
  ASSERT_EQ(later.positions.size(), 3u);
  ASSERT_EQ(kite->mesh.vertices.size(), 3u);
  for (size_t i = 0; i < 3; ++i) {
    expectNear(kite->mesh.vertices[i].normal, PhVector3f(0, 1, 0));
    expectNear(later.positions[i],
               kite->mesh.vertices[i].position + PhVector3f(0, 0.5f, 0));
    expectNear(later.normals[i], PhVector3f(0, 0, 1));
  }
}

TEST_F(PhUsdMoving, KeepsTimeWithWhatElseMoves) {
  read(stage(kTenASecond) + R"(
def Xform "Cart"
{
    double3 xformOp:translate.timeSamples = { 0: (0, 0, 0), 20: (2, 0, 0) }
    uniform token[] xformOpOrder = ["xformOp:translate"]
    def Mesh "Flag"
    {
        int[] faceVertexCounts = [3]
        int[] faceVertexIndices = [0, 1, 2]
        point3f[] points.timeSamples = {
            5: [(0, 0, 0), (1, 0, 0), (0, 1, 0)],
            15: [(0, 0, 0), (1, 0, 1), (0, 1, 0)],
        }
    }
}
)");
  const Ph3dDecodePrimitive *flag = primitive("Cart/Flag");
  ASSERT_NE(flag, nullptr);
  EXPECT_EQ(flag->moves, (std::vector<double>{0.5, 1.5}));
  ASSERT_EQ(result.animations.size(), 1u);
  EXPECT_NEAR(result.animations[0].channels[0].times.front(), 0.0f, 1e-6f);
  EXPECT_NEAR(result.animations[0].channels[0].times.back(), 2.0f, 1e-6f);
}

TEST_F(PhUsdMoving, StopsWhereTheStageDoes) {
  read(stage("startTimeCode = 5\n    endTimeCode = 15\n    "
             "timeCodesPerSecond = 10") +
       R"(
def Mesh "Bar"
{
    int[] faceVertexCounts = [3]
    int[] faceVertexIndices = [0, 1, 2]
    point3f[] points.timeSamples = {
        0: [(0, 0, 0), (1, 0, 0), (0, 1, 0)],
        20: [(0, 0, 0), (1, 0, 0), (0, 5, 0)],
    }
}
)");
  const Ph3dDecodePrimitive *bar = primitive("Bar");
  ASSERT_NE(bar, nullptr);
  EXPECT_EQ(bar->moves, (std::vector<double>{0.0, 1.0}));
  const auto highest = [](const std::vector<PhVector3f> &points) {
    float highest = 0.0f;
    for (const PhVector3f &point : points)
      highest = std::max(highest, point.y());
    return highest;
  };
  EXPECT_NEAR(highest(moment("Bar", 0).positions), 2.0f, 1e-5f);
  EXPECT_NEAR(highest(moment("Bar", 1).positions), 4.0f, 1e-5f);
}

// Of many programs every frame has the faces too, the same ones over and over.
TEST_F(PhUsdMoving, TellsFacesThatChangeFromThoseSaidAgain) {
  read(stage(kTenASecond) + R"(
def Mesh "Foam"
{
    int[] faceVertexCounts.timeSamples = { 0: [3], 1: [3], 2: [3, 3], 3: [] }
    int[] faceVertexIndices.timeSamples = {
        0: [0, 1, 2], 1: [0, 1, 2], 2: [0, 1, 2, 0, 2, 3], 3: []
    }
    point3f[] points.timeSamples = {
        0: [(0, 0, 0), (1, 0, 0), (0, 1, 0)],
        1: [(0, 0, 0), (2, 0, 0), (0, 1, 0)],
        2: [(0, 0, 0), (1, 0, 0), (0, 1, 0), (-1, 0, 0)],
        3: [],
    }
}
)");
  ASSERT_NE(primitive("Foam"), nullptr);
  ASSERT_EQ(primitive("Foam")->moves.size(), 4u);
  EXPECT_EQ(moment("Foam", 1).positions.size(), 3u);
  const Ph3dDecodeMoment more = moment("Foam", 2);
  EXPECT_TRUE(more.positions.empty());
  EXPECT_EQ(more.mesh.indices.size(), 6u);
  // Wound as all the engine's are: what decode() gives of the same triangle.
  const auto wayOf = [](const Ph3dDecodeMesh &mesh) {
    const auto at = [&](int i) {
      return mesh.vertices[mesh.indices[i]].position.toEigen();
    };
    const Eigen::Vector3f way = (at(1) - at(0)).cross(at(2) - at(0));
    return way.z();
  };
  EXPECT_GT(wayOf(more.mesh) * wayOf(primitive("Foam")->mesh), 0.0f);
  // Then it is gone, which is no fault.
  const Ph3dDecodeMoment gone = moment("Foam", 3);
  EXPECT_TRUE(gone.positions.empty());
  EXPECT_TRUE(gone.mesh.vertices.empty());
}

TEST_F(PhUsdMoving, MayBeginWithNothing) {
  read(stage(kTenASecond) + R"(
def Mesh "Water"
{
    int[] faceVertexCounts.timeSamples = { 0: [], 1: [3], 2: [3] }
    int[] faceVertexIndices.timeSamples = { 0: [], 1: [0, 1, 2], 2: [0, 1, 2] }
    point3f[] points.timeSamples = {
        0: [],
        1: [(0, 0, 0), (1, 0, 0), (0, 1, 0)],
        2: [(0, 0, 0), (2, 0, 0), (0, 1, 0)],
    }
}
)");
  ASSERT_NE(primitive("Water"), nullptr);
  EXPECT_TRUE(primitive("Water")->mesh.vertices.empty());
  EXPECT_TRUE(moment("Water", 0).mesh.vertices.empty());
  EXPECT_EQ(moment("Water", 1).mesh.vertices.size(), 3u);
  EXPECT_EQ(moment("Water", 2).mesh.vertices.size(), 3u);

  // And is drawn once it is there.
  auto model = PhSceneContainer3dResource::createFor(path);
  ASSERT_TRUE(model->loadSource(path));
  const auto root = PhScene3dArchive::instantiateContainer(*model);
  ASSERT_NE(root, nullptr);
  PhNode3d *water = root->findByPath("Water");
  ASSERT_NE(water, nullptr);
  auto *moving = water->getComponent<PhMovingMeshComponent3d>();
  ASSERT_NE(moving, nullptr);
  for (const double time : {0.0, 0.1}) {
    moving->setTime(time);
    const auto end =
        std::chrono::steady_clock::now() + std::chrono::seconds(10);
    do {
      moving->move();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } while (moving->hasLiveContent() &&
             std::chrono::steady_clock::now() < end);
    ASSERT_NE(moving->movedMesh(), nullptr) << moving->status().message;
    EXPECT_EQ(moving->movedMesh()->vertexCount(), time > 0.0 ? 3u : 0u);
  }
}

TEST_F(PhUsdMoving, KeepsTheFacesOfItsMaterialsApart) {
  read(stage(kTenASecond) + R"(
def Mesh "Cake" (
    prepend apiSchemas = ["MaterialBindingAPI"]
)
{
    uniform token subsetFamily:materialBind:familyType = "nonOverlapping"
    int[] faceVertexCounts.timeSamples = { 0: [3], 1: [3, 3], 2: [3, 3, 3] }
    int[] faceVertexIndices.timeSamples = {
        0: [0, 1, 2], 1: [0, 1, 2, 0, 1, 2], 2: [0, 1, 2, 0, 1, 2, 0, 1, 2]
    }
    point3f[] points = [(0, 0, 0), (1, 0, 0), (0, 1, 0)]
    def GeomSubset "Inside" (
        prepend apiSchemas = ["MaterialBindingAPI"]
    )
    {
        uniform token elementType = "face"
        uniform token familyName = "materialBind"
        int[] indices.timeSamples = { 0: [], 1: [1], 2: [1, 2] }
    }
}
)");
  const Ph3dDecodePrimitive *inside = primitive("Cake/Inside");
  const Ph3dDecodePrimitive *rest = primitive("Cake");
  ASSERT_NE(inside, nullptr);
  ASSERT_NE(rest, nullptr);
  EXPECT_TRUE(inside->mesh.indices.empty());
  EXPECT_EQ(rest->mesh.indices.size(), 3u);
  EXPECT_EQ(moment("Cake/Inside", 1).mesh.indices.size(), 3u);
  EXPECT_EQ(moment("Cake/Inside", 2).mesh.indices.size(), 6u);
  EXPECT_EQ(moment("Cake", 2).mesh.indices.size(), 3u);
}

// A range that only has one of its frames in it.
TEST_F(PhUsdMoving, StandsStillWhereTheStageHasOneFrameOfIt) {
  read(stage("startTimeCode = 10\n    endTimeCode = 20") + R"(
def Mesh "Cake" (
    prepend apiSchemas = ["MaterialBindingAPI"]
)
{
    uniform token subsetFamily:materialBind:familyType = "nonOverlapping"
    int[] faceVertexCounts.timeSamples = { 0: [3], 1: [3, 3] }
    int[] faceVertexIndices.timeSamples = {
        0: [0, 1, 2], 1: [0, 1, 2, 0, 1, 2]
    }
    point3f[] points = [(0, 0, 0), (1, 0, 0), (0, 1, 0)]
    def GeomSubset "All" (
        prepend apiSchemas = ["MaterialBindingAPI"]
    )
    {
        uniform token elementType = "face"
        uniform token familyName = "materialBind"
        int[] indices.timeSamples = { 0: [], 1: [0, 1] }
    }
}
)");
  ASSERT_EQ(result.primitives.size(), 1u);
  EXPECT_EQ(result.primitives[0].key, "Cake/All");
  EXPECT_EQ(result.primitives[0].mesh.indices.size(), 6u);
  EXPECT_TRUE(result.primitives[0].moves.empty());
}

TEST_F(PhUsdMoving, TakesColoursThatChange) {
  read(stage(kTenASecond) + R"(
def Mesh "Lamp"
{
    int[] faceVertexCounts = [3]
    int[] faceVertexIndices = [0, 1, 2]
    point3f[] points = [(0, 0, 0), (1, 0, 0), (0, 1, 0)]
    color3f[] primvars:displayColor.timeSamples = {
        0: [(1, 0, 0)], 1: [(0, 1, 0)]
    }
}
)");
  ASSERT_NE(primitive("Lamp"), nullptr);
  EXPECT_NEAR(primitive("Lamp")->mesh.vertices[0].color.r, 1.0f, 1e-6f);
  const Ph3dDecodeMoment later = moment("Lamp", 1);
  ASSERT_EQ(later.mesh.vertices.size(), 3u);
  EXPECT_NEAR(later.mesh.vertices[0].color.r, 0.0f, 1e-6f);
  EXPECT_NEAR(later.mesh.vertices[0].color.g, 1.0f, 1e-6f);
}

TEST_F(PhUsdMoving, SwellsAShape) {
  read(stage(kTenASecond) + R"(
def Sphere "Ball"
{
    double radius.timeSamples = { 0: 1, 10: 3 }
}
)");
  const Ph3dDecodePrimitive *ball = primitive("Ball");
  ASSERT_NE(ball, nullptr);
  const Ph3dDecodeMoment later = moment("Ball", 1);
  ASSERT_EQ(later.positions.size(), ball->mesh.vertices.size());
  for (size_t i = 0; i < later.positions.size(); ++i)
    expectNear(later.positions[i], ball->mesh.vertices[i].position * 3.0f);
}

// What is put about, and what a skeleton bends, stays as it is at first.
TEST_F(PhUsdMoving, SharesAmongInstancesButNotAmongCopies) {
  read(stage(kTenFrames) + R"(
class Xform "_Thing"
{
)" + kSheet +
       R"(
}
def "A" (
    instanceable = true
    inherits = </_Thing>
)
{
}
def "B" (
    instanceable = true
    inherits = </_Thing>
)
{
}
def PointInstancer "Many"
{
    int[] protoIndices = [0, 0]
    point3f[] positions = [(0, 0, 0), (5, 0, 0)]
    rel prototypes = </Many/Thing>
    def "Thing" (
        instanceable = true
        inherits = </_Thing>
    )
    {
    }
}
def "C" (
    instanceable = true
    inherits = </_Thing>
)
{
}
)");
  ASSERT_EQ(result.primitives.size(), 2u);
  int moving = -1;
  for (size_t i = 0; i < 2; ++i)
    if (!result.primitives[i].moves.empty())
      moving = static_cast<int>(i);
  ASSERT_GE(moving, 0);
  EXPECT_TRUE(result.primitives[1 - moving].moves.empty());
  EXPECT_NE(result.primitives[0].key, result.primitives[1].key);
  int drawn = 0;
  for (const Ph3dDecodeNode &node : result.nodes) {
    if (node.primitives.empty())
      continue;
    EXPECT_EQ(node.primitives[0] == moving, node.copies < 0) << node.name;
    drawn += node.primitives[0] == moving;
  }
  EXPECT_EQ(drawn, 3);
  EXPECT_EQ(moment(result.primitives[moving].key, 1).positions.size(), 8u);
}

TEST_F(PhUsdMoving, ZoomsACamera) {
  read(stage(kTenASecond) + R"(
def Camera "Eye"
{
    float verticalAperture = 24
    float horizontalAperture = 36
    float focalLength.timeSamples = { 0: 12, 10: 24 }
}
)");
  ASSERT_EQ(result.animations.size(), 1u);
  const auto &channels = result.animations[0].channels;
  ASSERT_EQ(channels.size(), 1u);
  EXPECT_EQ(channels[0].property, Ph3dDecodeChannel::Property::FieldOfView);
  EXPECT_NEAR(channels[0].values.front(), 90.0f, 1e-3f);
  EXPECT_NEAR(channels[0].values.back(), 53.1301f, 1e-3f);
  EXPECT_NEAR(channels[0].times.back(), 1.0f, 1e-6f);
}

TEST_F(PhUsdMoving, ReadsTheFileAgainWhenItChanged) {
  const auto text = [](const std::string &height) {
    return stage(kTenASecond) + R"(
def Mesh "Bar"
{
    int[] faceVertexCounts = [3]
    int[] faceVertexIndices = [0, 1, 2]
    point3f[] points.timeSamples = {
        0: [(0, 0, 0), (1, 0, 0), (0, 1, 0)],
        1: [(0, 0, 0), (1, 0, 0), (0, )" +
           height + R"(, 0)],
    }
}
)";
  };
  const auto height = [&] {
    float highest = 0.0f;
    for (const PhVector3f &point : moment("Bar", 1).positions)
      highest = std::max(highest, point.y());
    return highest;
  };
  read(text("2"));
  EXPECT_NEAR(height(), 2.0f, 1e-6f);
  // With a word from nobody.
  files.usda("a.usda", text("30"));
  EXPECT_NEAR(height(), 30.0f, 1e-6f);
  read(text("400"));
  EXPECT_NEAR(height(), 400.0f, 1e-6f);

  // While others read on, who get one or the other.
  std::atomic<bool> isOver = false;
  std::atomic<int> odd = 0;
  std::vector<std::thread> readers;
  for (int i = 0; i < 4; ++i)
    readers.emplace_back([&] {
      while (!isOver) {
        Ph3dDecodeMoment now;
        std::string error;
        // Half written it may be no stage at all.
        if (codec.decodeMoment(path, {}, "Bar", 1, now, error) &&
            now.positions.size() != 3)
          ++odd;
      }
    });
  for (int i = 0; i < 30; ++i) {
    files.usda("a.usda", text(std::to_string(i + 2)));
    Ph3dDecodeResult again;
    EXPECT_TRUE(codec.decode(path, again));
  }
  isOver = true;
  for (std::thread &reader : readers)
    reader.join();
  EXPECT_EQ(odd, 0);
  EXPECT_NEAR(height(), 31.0f, 1e-6f);

  // Nothing moves in it now.
  files.usda("a.usda", stage() + "def Xform \"Bar\"\n{\n}\n");
  Ph3dDecodeMoment none;
  std::string error;
  EXPECT_FALSE(codec.decodeMoment(path, {}, "Bar", 1, none, error));
  EXPECT_FALSE(error.empty());
}

// A file for each frame, and one that has them all.
TEST_F(PhUsdMoving, ReadsValueClips) {
  std::string paths;
  for (int i = 0; i < 4; ++i) {
    const std::string number = std::to_string(i);
    files.usda("clip" + number + ".usda",
               "over \"Bar\"\n{\n    point3f[] points.timeSamples = { " +
                   number + ": [(0, 0, 0), (1, 0, 0), (0, " + number +
                   ", 0)] }\n}\n");
    paths += (i ? ", @./clip" : "@./clip") + number + ".usda@";
  }
  read(stage(kTenASecond) + R"(
def Mesh "Bar" (
    clips = {
        dictionary default = {
            asset[] assetPaths = [)" +
       paths + R"(]
            string primPath = "/Bar"
            double2[] active = [(0, 0), (1, 1), (2, 2), (3, 3)]
            double2[] times = [(0, 0), (3, 3)]
        }
    }
)
{
    int[] faceVertexCounts = [3]
    int[] faceVertexIndices = [0, 1, 2]
    point3f[] points
}
)");
  const Ph3dDecodePrimitive *bar = primitive("Bar");
  ASSERT_NE(bar, nullptr);
  ASSERT_EQ(bar->moves.size(), 4u);
  for (size_t i = 0; i < 4; ++i) {
    const Ph3dDecodeMoment now = moment("Bar", i);
    ASSERT_EQ(now.positions.size(), 3u);
    float highest = 0.0f;
    for (const PhVector3f &point : now.positions)
      highest = std::max(highest, point.y());
    EXPECT_NEAR(highest, static_cast<float>(i), 1e-6f);
  }
}

TEST_F(PhUsdMoving, StandsAFileThatWasCutShort) {
  const std::string text = files.usda("a.usda", stage(kTenFrames) + kSheet);
  path = (files.root() / "a.usdc").generic_string();
  ASSERT_TRUE(pxr::UsdStage::Open(text)->Export(path));
  ASSERT_TRUE(codec.decode(path, result));
  EXPECT_EQ(moment("Sheet", 2).positions.size(), 8u);
  const auto size = std::filesystem::file_size(path);
  for (const auto left : {size - 1, size / 2, std::uintmax_t(10)}) {
    std::filesystem::resize_file(path, left);
    Ph3dDecodeMoment now;
    std::string error;
    EXPECT_FALSE(codec.decodeMoment(path, {}, "Sheet", 1, now, error)) << left;
    EXPECT_FALSE(error.empty());
  }
}

TEST_F(PhUsdMoving, PlaysInAScene) {
  path = files.usda("a.usda", stage(kTenFrames) + kSheet);
  auto model = PhSceneContainer3dResource::createFor(path);
  ASSERT_TRUE(model->loadSource(path));
  const auto root = PhScene3dArchive::instantiateContainer(*model);
  ASSERT_NE(root, nullptr);
  PhNode3d *sheet = root->findByPath("Sheet");
  ASSERT_NE(sheet, nullptr);
  auto *moving = sheet->getComponent<PhMovingMeshComponent3d>();
  ASSERT_NE(moving, nullptr);

  ASSERT_EQ(model->animations().size(), 1u);
  PhAnimationPlayer player;
  PhAnimationClip clip = *model->animations()[0].clip->clip();
  EXPECT_NEAR(clip.effectiveDuration(), 1.0, 1e-6);
  clip.setLoop(false);
  player.setClip(clip);
  // Halfway to the sixth frame.
  player.setTime(0.25);
  player.evaluate(root->getComponent<PhAnimationComponent3d>()->nodeFinder());
  EXPECT_NEAR(moving->time(), 0.25, 1e-6);
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  do {
    moving->move();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  } while (moving->hasLiveContent() && std::chrono::steady_clock::now() < end);
  const PhMesh3dResource *drawn =
      sheet->getComponent<PhMeshComponent3d>()->drawnMesh();
  ASSERT_NE(drawn, nullptr);
  ASSERT_EQ(drawn, moving->movedMesh()) << moving->status().message;
  float furthest = 0.0f, highest = 0.0f;
  for (const PhMesh3d::Vertex &vertex : drawn->mesh()->vertices()) {
    furthest = std::max(furthest, vertex.position.x());
    highest = std::max(highest, vertex.position.y());
  }
  EXPECT_NEAR(furthest, 1.5f, 1e-5f);
  EXPECT_NEAR(highest, 0.5f, 1e-5f);
}
