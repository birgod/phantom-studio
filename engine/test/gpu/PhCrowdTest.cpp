#include <PhEngine.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <gpu/PhGpuServer.hpp>
#include <render/PhCopyPoses.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/animation/PhAnimationClipResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhAnimationComponent3d.hpp>
#include <scene/3d/components/PhCrowdComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshCopiesComponent3d.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <mutex>
#include <numbers>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// Copies of a model that walk about, and how they move their legs.
namespace {

class PhCrowdTest : public ::testing::Test {
protected:
  static bool _engineReady;
  static void SetUpTestSuite() {
    _engineReady = PhEngine::instance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::instance().finalize();
  }
  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
  }
};
bool PhCrowdTest::_engineReady = false;

void show(PhNode3d &node, const PhVector3f &size) {
  auto shape = std::make_shared<PhMeshComponent3d>();
  shape->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeBoxGeometry(size.x(), size.y(), size.z()))));
  node.addComponent(shape);
}

// Its leg goes up and down in `length` seconds, and it along +Z by `far`.
std::shared_ptr<PhAnimationClipResource> clip(const std::string &name,
                                              double length, float far) {
  PhAnimationClip clip;
  const auto key = [&](const char *path, double time, PhVector3f value) {
    clip.recordValue(path, "Vector3f", time, PhVariant::fromReference(value),
                     PhKeyInterp::Linear);
  };
  key("Leg:position", 0.0, {0.0f, 0.5f, 0.0f});
  key("Leg:position", length * 0.5, {0.0f, 0.8f, 0.0f});
  key("Leg:position", length, {0.0f, 0.5f, 0.0f});
  key("Leg/Root:position", 0.0, {0.0f, 0.0f, 0.0f});
  key("Leg/Root:position", length, {0.0f, 0.0f, far});
  auto resource = std::make_shared<PhAnimationClipResource>();
  resource->setName(name);
  resource->setClip(clip);
  return resource;
}

struct Stage {
  PhScene3d scene;
  PhNode3d *model = nullptr;
  PhNode3d *node = nullptr;
  std::shared_ptr<PhMeshCopiesComponent3d> copies =
      std::make_shared<PhMeshCopiesComponent3d>();
  std::shared_ptr<PhCrowdComponent3d> crowd =
      std::make_shared<PhCrowdComponent3d>();

  Stage() {
    auto *models = scene.rootNode()->createChild("Models");
    models->setActive(false);
    model = models->createChild("Man");
    show(*model->createChild("Leg"), {0.3f, 1.0f, 0.3f});
    node = scene.rootNode()->createChild("Crowd");
    copies->setShapes(PhRef<PhNode3d>(models));
    copies->change(&PhMeshCopySettings::gridCount, PhVector3i(5, 1, 5),
                   "gridCount");
    copies->change(&PhMeshCopySettings::spacing, PhVector3f(1.0f, 1.0f, 1.0f),
                   "spacing");
    node->addComponent(copies);
    node->addComponent(crowd);
  }
  PhNode3d *at(const std::string &name, const PhVector3f &place,
               PhNode3d *parent = nullptr) {
    auto *made = (parent ? parent : scene.rootNode())->createChild(name);
    made->transform().setPosition(place);
    return made;
  }
  void run(double seconds, double frame = 1.0 / 60.0) {
    for (double t = 0.0; t < seconds - 1e-9; t += frame) {
      scene.step(frame);
      std::lock_guard lock(PhGpuServer::renderMutex());
      scene.updateContent();
    }
  }
};

} // namespace

TEST_F(PhCrowdTest, WalkToAGoalAndStandAboutIt) {
  Stage stage;
  stage.crowd->setGoals(PhRef<PhNode3d>(stage.at("Goal", {12.0f, 0.0f, 0.0f})));
  stage.crowd->setArrival(PhCrowdArrival::Stay);
  stage.scene.start();
  stage.run(0.1);
  ASSERT_EQ(stage.crowd->count(), 25);
  EXPECT_EQ(stage.crowd->arrived(), 0);
  stage.run(2.0);
  for (const float speed : stage.crowd->speeds())
    EXPECT_LT(speed, 2.0f);
  stage.run(20.0);
  EXPECT_EQ(stage.crowd->arrived(), 25) << stage.crowd->status().message;
  for (const PhVector3f &place : stage.crowd->places())
    EXPECT_LT((place - PhVector3f(12.0f, 0.0f, 0.0f)).norm(), 4.0f);
  // They are drawn there.
  const auto copies = stage.copies->readCopies();
  ASSERT_EQ(copies.size(), 25u);
  EXPECT_NEAR(copies[7].rows[3], stage.crowd->places()[7].x(), 1e-4f);
  EXPECT_NEAR(copies[7].rows[11], stage.crowd->places()[7].z(), 1e-4f);

  // Stopped, they stand where they stood.
  stage.scene.stop();
  stage.run(0.05);
  EXPECT_EQ(stage.crowd->moved(), nullptr);
}

TEST_F(PhCrowdTest, GoRoundObstaclesOnTheGround) {
  Stage stage;
  auto *ground = stage.at("Ground", {5.0f, 0.9f, 0.0f});
  show(*ground, {24.0f, 0.2f, 16.0f});
  auto *wall = stage.at("Wall", {6.0f, 2.0f, 0.0f});
  show(*wall, {0.5f, 2.0f, 8.0f});
  stage.crowd->setGround(PhRef<PhNode3d>(ground));
  stage.crowd->setObstacles(PhRef<PhNode3d>(wall));
  stage.crowd->setGoals(PhRef<PhNode3d>(stage.at("Goal", {12.0f, 0.0f, 0.0f})));
  stage.crowd->setArrival(PhCrowdArrival::Stay);
  stage.scene.start();
  for (int i = 0; i < 60; ++i) {
    stage.run(0.5);
    for (const PhVector3f &place : stage.crowd->places()) {
      EXPECT_NEAR(place.y(), 1.0f, 1e-3f);
      EXPECT_FALSE(std::abs(place.x() - 6.0f) < 0.3f &&
                   std::abs(place.z()) < 4.0f)
          << place.x() << " " << place.z();
    }
  }
  EXPECT_EQ(stage.crowd->arrived(), 25) << stage.crowd->status().message;
}

// The clip that is called so, as long a step as it takes, and no more of it
// than it goes fast.
TEST_F(PhCrowdTest, TheLegsGoAsFastAsTheyDo) {
  Stage stage;
  auto animation = std::make_shared<PhAnimationComponent3d>();
  stage.model->addComponent(animation);
  stage.model->findByPath("Leg")->createChild("Root");
  const auto idle = clip("Man Idle", 2.0, 0.0f);
  const auto walk = clip("Man Walk", 1.0, 0.0f);
  const auto run = clip("Man Run", 0.5, 0.0f);
  animation->setClip(PhRef<PhAnimationResource>(idle));
  animation->setClips({walk, run});
  stage.crowd->setWalkSpeed(1.5f);
  stage.crowd->setRunSpeed(4.0f);
  stage.crowd->setSpeed({1.5f, 1.5f});
  stage.crowd->setGoals(
      PhRef<PhNode3d>(stage.at("Goal", {200.0f, 0.0f, 0.0f})));
  stage.scene.start();
  stage.run(0.02);
  EXPECT_EQ(stage.copies->posing(), PhCopyPosing::Posed)
      << stage.crowd->status().message;
  const auto clips = stage.copies->posedClips();
  ASSERT_EQ(clips.size(), 3u);
  EXPECT_NEAR(clips[0].length, 2.0, 1e-9);
  EXPECT_NEAR(clips[1].length, 1.0, 1e-9);
  EXPECT_NEAR(clips[2].length, 0.5, 1e-9);
  PhPoseMix standing = stage.crowd->mixOf(3, clips);
  EXPECT_GT(standing[0].weight, 0.8f);

  stage.run(4.0);
  // Somebody in front, with nobody in the way.
  const auto places = stage.crowd->places();
  const auto first = static_cast<uint32_t>(
      std::ranges::max_element(
          places, {}, [](const PhVector3f &place) { return place.x(); }) -
      places.begin());
  const PhPoseMix before = stage.crowd->mixOf(first, clips);
  EXPECT_LT(before[0].weight, 0.01f);
  EXPECT_GT(before[1].weight, 0.95f);
  const PhVector3f was = stage.crowd->places()[first];
  stage.run(0.5);
  const float gone = (stage.crowd->places()[first] - was).norm();
  const PhPoseMix after = stage.crowd->mixOf(first, clips);
  double turned = after[1].time - before[1].time;
  turned -= std::floor(turned);
  EXPECT_NEAR(turned, gone / 1.5f, 0.03);

  // In a hurry they run.
  stage.crowd->setSpeed({4.0f, 4.0f});
  stage.run(3.0);
  EXPECT_GT(stage.crowd->mixOf(first, clips)[2].weight, 0.8f);
}

// An imported model looks to -Z: that side goes first, not its back.
TEST_F(PhCrowdTest, TheyLookWhereTheyGo) {
  Stage stage;
  stage.crowd->setGoals(
      PhRef<PhNode3d>(stage.at("Goal", {200.0f, 0.0f, 0.0f})));
  const auto looksAlongX = [&] {
    float least = 1.0f;
    for (const PhMeshCopy &copy : stage.copies->readCopies())
      least = std::min(least, -copy.rows[2]); // where its -Z is
    return least;
  };
  stage.scene.start();
  stage.run(3.0);
  ASSERT_EQ(stage.crowd->count(), 25);
  EXPECT_GT(looksAlongX(), 0.8f);

  // Turned about at once, and so from the beginning as well.
  const auto isBackwards = [&] {
    for (const PhMeshCopy &copy : stage.copies->readCopies())
      if (copy.rows[2] < 0.8f)
        return false;
    return true;
  };
  stage.crowd->setFront(PhCrowdFront::PlusZ);
  stage.run(0.05);
  EXPECT_TRUE(isBackwards());
  stage.crowd->startAgain();
  stage.run(3.0);
  EXPECT_TRUE(isBackwards());
}

TEST_F(PhCrowdTest, StartAgainAndRoam) {
  Stage stage;
  stage.crowd->setGoals(PhRef<PhNode3d>(stage.at("Goal", {5.0f, 0.0f, 0.0f})));
  stage.crowd->setArrival(PhCrowdArrival::StartAgain);
  stage.scene.start();
  float most = -1e9f, least = 1e9f;
  for (int i = 0; i < 30; ++i) {
    stage.run(0.5);
    for (const PhVector3f &place : stage.crowd->places()) {
      most = std::max(most, place.x());
      if (i > 20)
        least = std::min(least, place.x());
    }
  }
  EXPECT_GT(most, 3.5f);
  EXPECT_LT(least, 1.5f); // some came back

  Stage free;
  free.scene.start();
  free.run(0.1);
  const auto before = free.crowd->places();
  free.run(4.0);
  const auto after = free.crowd->places();
  int gone = 0;
  for (size_t i = 0; i < after.size(); ++i)
    gone += (after[i] - before[i]).norm() > 1.0f;
  EXPECT_GT(gone, 15);
}
