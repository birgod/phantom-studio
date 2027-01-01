#include <PhEngine.hpp>
#include <animation/PhAnimationPlayer.hpp>
#include <codec/3d/Ph3dClip.hpp>
#include <codec/3d/Ph3dCodec.hpp>
#include <codec/PhCodecs.hpp>
#include <core/PhMesh3d.hpp>
#include <core/PhShowClock.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhMeshMotion3dResource.hpp>
#include <resource/3d/PhSceneContainer3dResource.hpp>
#include <resource/animation/PhAnimationClipResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dArchive.hpp>
#include <scene/3d/components/PhAnimationComponent3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMovingMeshComponent3d.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

// Models whose meshes move by themselves, from a codec that reads them moment
// by moment to what is drawn.
namespace {

// What the file holds: a triangle that rises a metre from each moment to the
// next, half a second later. "others" has one triangle more at each instead.
class MovingCodec : public Ph3dCodecInterface {
public:
  static inline Ph3dDecodeResult file;
  static inline std::atomic<bool> isSlow = false, isTorn = false;
  static inline std::atomic<int> reads = 0;

  const char *name() const override { return "moving-test"; }
  const std::vector<std::string> &extensions() const override {
    static const std::vector<std::string> extensions{"movingtest"};
    return extensions;
  }
  bool decode(const std::string &, Ph3dDecodeResult &out,
              const Ph3dDecodeParams &) const override {
    out = file;
    return true;
  }
  bool decodeMoment(const std::string &, const Ph3dDecodeParams &,
                    const std::string &key, size_t index, Ph3dDecodeMoment &out,
                    std::string &error) const override {
    while (isSlow)
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    ++reads;
    if (isTorn) {
      error = "the file is torn";
      return false;
    }
    if (key == "others") {
      out.mesh = triangles(index);
      return true;
    }
    for (const auto &vertex : triangles(1).vertices)
      out.positions.push_back(vertex.position + PhVector3f(0, float(index), 0));
    out.normals.assign(3,
                       index % 2 ? PhVector3f(0, 0, -1) : PhVector3f(0, -1, 0));
    return true;
  }

  static Ph3dDecodeMesh triangles(size_t count) {
    Ph3dDecodeMesh mesh;
    for (size_t t = 0; t < count; ++t)
      for (const auto &at :
           {PhVector3f(0, 0, 0), PhVector3f(0, 1, 0), PhVector3f(1, 0, 0)}) {
        mesh.indices.push_back(static_cast<uint32_t>(mesh.vertices.size()));
        mesh.vertices.push_back({at, PhVector3f(0, -1, 0),
                                 PhColor(1.0f, 1.0f, 1.0f), PhVector2f(0, 0)});
      }
    return mesh;
  }
};

bool soon(const std::function<bool()> &is) {
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (!is()) {
    if (std::chrono::steady_clock::now() > end)
      return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return true;
}

class PhMovingModel : public ::testing::Test {
protected:
  std::shared_ptr<PhSceneContainer3dResource> model;
  std::unique_ptr<PhNode3d> root;
  PhMovingMeshComponent3d *moving = nullptr;
  PhMeshComponent3d *mesh = nullptr;

  void open(const std::string &key, size_t atFirst) {
    MovingCodec::isSlow = MovingCodec::isTorn = false;
    MovingCodec::reads = 0;
    auto &file = MovingCodec::file = {};
    file.primitives.resize(1);
    file.primitives[0].key = key;
    file.primitives[0].mesh = MovingCodec::triangles(atFirst);
    file.primitives[0].moves = {0.0, 0.5, 1.0, 1.5};
    file.nodes.resize(1);
    file.nodes[0].name = "Cloth";
    file.nodes[0].primitives = {0};
    model = std::make_shared<PhSceneContainer3dResource>();
    ASSERT_TRUE(model->loadFromFile("a.movingtest"));
    model->load();
    root = PhScene3dArchive::instantiateContainer(*model);
    ASSERT_NE(root, nullptr);
    PhNode3d *node = root->findByPath("Cloth");
    ASSERT_NE(node, nullptr);
    moving = node->getComponent<PhMovingMeshComponent3d>();
    mesh = node->getComponent<PhMeshComponent3d>();
    ASSERT_NE(moving, nullptr);
    ASSERT_NE(mesh, nullptr);
  }
  void TearDown() override { MovingCodec::isSlow = false; }

  void at(double time) {
    moving->setTime(time);
    ASSERT_TRUE(soon([&] {
      moving->move();
      return !moving->hasLiveContent();
    }));
  }
  std::shared_ptr<PhMesh3d> drawn() const {
    PhMesh3dResource *resource = mesh->drawnMesh();
    return resource ? resource->mesh() : nullptr;
  }
  float height() const { return drawn()->vertices()[0].position.y(); }
};

} // namespace

PH_REGISTRATION {
  PhType<MovingCodec>("MovingTestCodec")
      .module("Test")
      .constructor<>()
      .base<Ph3dCodecInterface>();
}

TEST_F(PhMovingModel, PlaysWithTheModelsClip) {
  open("rising", 1);
  ASSERT_EQ(model->animations().size(), 1u);
  const auto clip = model->animations()[0].clip->clip();
  ASSERT_EQ(clip->tracks().size(), 1u);
  EXPECT_EQ(clip->tracks()[0].path(), "Cloth#MovingMeshComponent3d:time");
  EXPECT_NEAR(clip->effectiveDuration(), 1.5, 1e-9);
  EXPECT_NEAR(moving->duration(), 1.5, 1e-9);

  auto *animation = root->getComponent<PhAnimationComponent3d>();
  ASSERT_NE(animation, nullptr);
  PhAnimationPlayer player;
  player.setClip(*clip);
  player.setTime(1.0);
  player.evaluate(animation->nodeFinder());
  EXPECT_NEAR(moving->time(), 1.0, 1e-6);
  at(moving->time());
  EXPECT_NEAR(height(), 2.0f, 1e-5f);
  EXPECT_EQ(moving->status().severity, PhSeverity::Ok);
}

TEST_F(PhMovingModel, GoesBetweenTheMomentsOfTheFile) {
  open("rising", 1);
  at(0.25);
  EXPECT_NEAR(height(), 0.5f, 1e-5f);
  const PhVector3f normal = drawn()->vertices()[0].normal;
  EXPECT_NEAR(normal.y(), -std::sqrt(0.5f), 1e-5f);
  EXPECT_NEAR(normal.z(), -std::sqrt(0.5f), 1e-5f);
  moving->setSmooth(false);
  at(0.25);
  EXPECT_NEAR(height(), 0.0f, 1e-5f);
  // Before the first and after the last it is as it is there.
  moving->setSmooth(true);
  at(0.0);
  EXPECT_NEAR(height(), 0.0f, 1e-5f);
  at(9.0);
  EXPECT_NEAR(height(), 3.0f, 1e-5f);
  // The mesh itself is as it was.
  EXPECT_NEAR(mesh->mesh()->mesh()->vertices()[0].position.y(), 0.0f, 1e-6f);
}

// Another mesh at each moment: none at all at the first.
TEST_F(PhMovingModel, TakesAnotherMeshForEachMoment) {
  open("others", 0);
  at(0.0);
  ASSERT_NE(drawn(), nullptr);
  EXPECT_EQ(drawn()->vertexCount(), 0u);
  at(1.0);
  EXPECT_EQ(drawn()->vertexCount(), 6u);
  at(1.2);
  EXPECT_EQ(drawn()->vertexCount(), 6u) << "nothing goes between the two";
}

TEST_F(PhMovingModel, ReadsALoopOnce) {
  open("rising", 1);
  for (int round = 0; round < 3; ++round)
    for (const double time : {0.0, 0.5, 1.0, 1.5})
      at(time);
  EXPECT_EQ(MovingCodec::reads, 4);
}

// What is not there yet does not hold the picture up.
TEST_F(PhMovingModel, ShowsTheOneBeforeUntilTheNextIsRead) {
  open("rising", 1);
  MovingCodec::isSlow = true;
  moving->setTime(1.0);
  moving->move();
  EXPECT_TRUE(moving->hasLiveContent());
  EXPECT_NEAR(height(), 0.0f, 1e-6f) << "its own";
  MovingCodec::isSlow = false;
  at(1.0);
  EXPECT_NEAR(height(), 2.0f, 1e-5f);
}

TEST_F(PhMovingModel, SaysWhyItStandsStill) {
  open("rising", 1);
  MovingCodec::isTorn = true;
  at(0.5);
  EXPECT_EQ(moving->status().severity, PhSeverity::Error);
  EXPECT_NE(moving->status().message.find("torn"), std::string::npos);
  EXPECT_NEAR(height(), 0.0f, 1e-6f) << "its own again";
}

TEST_F(PhMovingModel, FollowsTheFileWhenItIsReadAgainOrMoved) {
  open("rising", 1);
  const auto before = moving->motion().shared();
  ASSERT_NE(before, nullptr);
  MovingCodec::file.primitives[0].moves = {0.0, 0.5};
  model->reload();
  EXPECT_EQ(moving->motion().shared(), before) << "what refers to it keeps it";
  EXPECT_NEAR(moving->duration(), 0.5, 1e-9);
  at(9.0);
  EXPECT_NEAR(height(), 1.0f, 1e-5f);
  model->sourceMoved("b.movingtest");
  EXPECT_EQ(before->source()->file, "b.movingtest");
  // And one that does not move any more.
  MovingCodec::file.primitives[0].moves.clear();
  model->reload();
  EXPECT_TRUE(model->motions().empty());
}

// The angle of a camera is a track of its own.
TEST_F(PhMovingModel, MovesTheAngleOfACamera) {
  auto &file = MovingCodec::file = {};
  file.nodes.resize(1);
  file.nodes[0].name = "Eye";
  file.nodes[0].camera = 0;
  file.cameras.resize(1);
  Ph3dClip clip;
  clip.add(0, Ph3dDecodeChannel::Property::FieldOfView, {2.0, 4.0},
           {20.0f, 40.0f});
  clip.finish("Zoom", clip.start(), 1.0, file);
  PhSceneContainer3dResource zoom;
  ASSERT_TRUE(zoom.loadSource("a.movingtest"));
  root = PhScene3dArchive::instantiateContainer(zoom);
  ASSERT_EQ(zoom.animations().size(), 1u);
  PhAnimationPlayer player;
  player.setClip(*zoom.animations()[0].clip->clip());
  player.setTime(1.0);
  player.evaluate(root->getComponent<PhAnimationComponent3d>()->nodeFinder());
  EXPECT_NEAR(root->findByPath("Eye")
                  ->getComponent<PhCameraComponent3d>()
                  ->fieldOfView(),
              30.0f, 1e-3f);
}

// ⚠️ Last: the clock cannot be let go of again (PhShowClock). A movie waits for
// what it shows.
TEST_F(PhMovingModel, AMovieLeavesNothingOut) {
  open("rising", 1);
  PhShowClock::drive(0);
  for (const double time : {1.5, 0.0, 1.0}) {
    moving->setTime(time);
    moving->move();
    EXPECT_FALSE(moving->hasLiveContent());
    EXPECT_NEAR(height(), float(time * 2.0), 1e-5f);
  }
}
