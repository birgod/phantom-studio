#include <PhEngine.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <gpu/PhGpuServer.hpp>
#include <render/PhCopyPoses.hpp>
#include <render/PhPostProcessChain.hpp>
#include <render/PhSceneShot.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhSkin3dResource.hpp>
#include <resource/animation/PhAnimationClipResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhPoseBaker3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/PhSceneShots3d.hpp>
#include <scene/3d/components/PhAnimationComponent3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhCopyAnimationComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshCopiesComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhSkinComponent3d.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <mutex>
#include <numbers>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// Copies of a model that each play animation have to look as the model itself
// would, set to that moment in that place.
namespace {

constexpr int kSize = 200;

class PhCopyPosesTest : public ::testing::Test {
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
bool PhCopyPosesTest::_engineReady = false;

std::shared_ptr<PhPbrMaterial3dResource> pbr(const PhColor &color) {
  auto material = std::make_shared<PhPbrMaterial3dResource>();
  material->setBaseColor(color);
  return material;
}

// A bar two high that stands on the ground, in slices, its upper half going
// with the second joint.
std::shared_ptr<PhMesh3dResource> bar() {
  std::vector<PhMesh3d::Vertex> vertices;
  std::vector<PhMesh3d::Influence> influences;
  std::vector<uint32_t> indices;
  constexpr int kSlices = 16;
  constexpr float kOut = 0.2f;
  const PhColor white(1.0f, 1.0f, 1.0f, 1.0f);
  for (int side = 0; side < 4; ++side) {
    const float turn = float(side) * std::numbers::pi_v<float> / 2.0f;
    const Eigen::AngleAxisf round(turn, Eigen::Vector3f::UnitY());
    const auto first = static_cast<uint32_t>(vertices.size());
    for (int i = 0; i <= kSlices; ++i) {
      const float y = 2.0f * float(i) / kSlices;
      const float upper = std::clamp((y - 0.75f) / 0.5f, 0.0f, 1.0f);
      for (const float x : {-kOut, kOut}) {
        vertices.push_back(
            {PhVector3f(Eigen::Vector3f(round * Eigen::Vector3f(x, y, kOut))),
             PhVector3f(Eigen::Vector3f(round * Eigen::Vector3f::UnitZ())),
             white, PhVector2f::Zero()});
        PhMesh3d::Influence influence;
        influence.joints = {0, 1, 0, 0};
        influence.weights = PhVector4f(1.0f - upper, upper, 0.0f, 0.0f);
        influences.push_back(influence);
      }
    }
    for (uint32_t i = 0; i < kSlices; ++i) {
      const uint32_t a = first + i * 2;
      for (const uint32_t at : {a, a + 1, a + 3, a, a + 3, a + 2})
        indices.push_back(at);
    }
  }
  auto mesh = std::make_shared<PhMesh3d>();
  mesh->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(PhMesh3d::Vertex)),
      static_cast<uint32_t>(vertices.size()));
  mesh->setIndexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(indices.data()),
                  indices.size() * sizeof(uint32_t)),
      static_cast<uint32_t>(indices.size()));
  mesh->setInfluences(std::move(influences));
  return std::make_shared<PhMesh3dResource>(std::move(mesh));
}

template <typename T>
void key(PhAnimationClip &clip, const std::string &path, const char *type,
         double time, T value) {
  clip.recordValue(path, type, time, PhVariant::fromReference(value),
                   PhKeyInterp::Linear);
}

PhQuaternionf about(const PhVector3f &axis, float degrees) {
  return PhQuaternionf(axis, degrees * std::numbers::pi_v<float> / 180.0f);
}

// Bows to the side and back, and goes `far` along +Z meanwhile.
std::shared_ptr<PhAnimationClipResource> bow(float degrees, float far = 0.0f) {
  PhAnimationClip clip;
  const std::string upper = "Hips/Spine:rotation";
  key(clip, upper, "Quaternionf", 0.0, PhQuaternionf::Identity());
  key(clip, upper, "Quaternionf", 0.5, about(PhVector3f::UnitZ(), degrees));
  key(clip, upper, "Quaternionf", 1.0, PhQuaternionf::Identity());
  key(clip, "Hips:position", "Vector3f", 0.0, PhVector3f(0.0f, 0.0f, 0.0f));
  key(clip, "Hips:position", "Vector3f", 1.0, PhVector3f(0.0f, 0.0f, far));
  auto resource = std::make_shared<PhAnimationClipResource>();
  resource->setClip(clip);
  return resource;
}

// A man of two bones, in a mesh that bends and with a hat that does not.
struct Man {
  PhNode3d *top = nullptr;
  PhNode3d *spine = nullptr;
  PhNode3d *body = nullptr;
  PhNode3d *hat = nullptr;
  std::shared_ptr<PhAnimationComponent3d> animation;

  Man(PhNode3d &parent, const std::string &name, const PhColor &color) {
    top = parent.createChild(name);
    auto *hips = top->createChild("Hips");
    spine = hips->createChild("Spine");
    spine->transform().setPosition({0.0f, 1.0f, 0.0f});
    body = show(*top, "Body", bar(), color);
    hat = show(*spine, "Hat",
               std::make_shared<PhMesh3dResource>(
                   PhPrimitiveMesh3d::makeBoxGeometry(0.7f, 0.2f, 0.7f)),
               {0.9f, 0.1f, 0.1f, 1.0f});
    hat->transform().setPosition({0.0f, 1.1f, 0.0f});
    auto skin = std::make_shared<PhSkin3dResource>();
    PhMatrix4f bind = PhMatrix4f::Identity();
    bind(1, 3) = -1.0f;
    skin->setJoints({{"Hips", PhMatrix4f::Identity()}, {"Hips/Spine", bind}});
    auto bends = std::make_shared<PhSkinComponent3d>();
    bends->setSkin(PhRef<PhSkin3dResource>(skin));
    bends->setSkeleton(PhRef<PhNode3d>(top));
    body->addComponent(bends);
    animation = std::make_shared<PhAnimationComponent3d>();
    top->addComponent(animation);
  }

  static PhNode3d *show(PhNode3d &parent, const std::string &name,
                        std::shared_ptr<PhMesh3dResource> mesh,
                        const PhColor &color) {
    auto *node = parent.createChild(name);
    auto shape = std::make_shared<PhMeshComponent3d>();
    shape->setMesh(PhRef<PhMesh3dResource>(std::move(mesh)));
    node->addComponent(shape);
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, pbr(color));
    node->addComponent(renderer);
    return node;
  }
};

using Picture = std::vector<PhColor>;

// A floor under a sun, and a node with copies.
struct Stage {
  PhScene3d scene;
  PhNode3d *models = nullptr;
  PhNode3d *node = nullptr;
  std::shared_ptr<PhMeshCopiesComponent3d> copies;
  std::shared_ptr<PhCopyAnimationComponent3d> plays;

  Stage() {
    scene.setAmbientLight(PhColor(0.2f, 0.2f, 0.2f, 1.0f));
    scene.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    auto *eye = scene.rootNode()->createChild("Camera");
    eye->transform().setPosition({0.0f, 2.5f, 7.0f});
    eye->transform().lookAt(PhVector3f(0.0f, 1.0f, 0.0f));
    auto camera = std::make_shared<PhCameraComponent3d>();
    eye->addComponent(camera);
    camera->setResolution({kSize, kSize});
    camera->setPerspective(50.0f, 0.1f, 100.0f);
    scene.setRuntimeCamera(camera.get());
    auto *sun = scene.rootNode()->createChild("Sun");
    sun->transform().setPosition({2.0f, 6.0f, 2.0f});
    sun->transform().lookAt(PhVector3f(0.0f, 0.0f, 0.0f));
    auto light = std::make_shared<PhLightComponent3d>();
    light->setLightType(PhLightComponent3d::LightType::Directional);
    light->setIntensity(2.0f);
    light->setCastShadows(true);
    sun->addComponent(light);
    Man::show(*scene.rootNode(), "Floor",
              std::make_shared<PhMesh3dResource>(
                  PhPrimitiveMesh3d::makeBoxGeometry(12.0f, 0.1f, 12.0f)),
              {0.8f, 0.8f, 0.8f, 1.0f})
        ->transform()
        .setPosition({0.0f, -0.05f, 0.0f});
    // As fine a shadow map whatever else is there.
    Man::show(*scene.rootNode(), "High",
              std::make_shared<PhMesh3dResource>(
                  PhPrimitiveMesh3d::makeBoxGeometry(0.01f, 0.01f, 0.01f)),
              {0.0f, 0.0f, 0.0f, 1.0f})
        ->transform()
        .setPosition({5.9f, 3.9f, 5.9f});
    models = scene.rootNode()->createChild("Models");
    models->setActive(false);
    scene.load();
  }

  // Three in a row, one second apart in a clip of any length.
  void copy() {
    node = scene.rootNode()->createChild("Crowd");
    node->transform().setPosition({-2.0f, 0.0f, 0.0f});
    copies = std::make_shared<PhMeshCopiesComponent3d>();
    copies->setShapes(PhRef<PhNode3d>(models));
    copies->change(&PhMeshCopySettings::layout, PhMeshCopyLayout::Line,
                   "layout");
    copies->change(&PhMeshCopySettings::count, 3, "count");
    copies->change(&PhMeshCopySettings::lineEnd, PhVector3f(4.0f, 0.0f, 0.0f),
                   "lineEnd");
    copies->change(&PhMeshCopySettings::align, false, "align");
    node->addComponent(copies);
    plays = std::make_shared<PhCopyAnimationComponent3d>();
    node->addComponent(plays);
  }

  void update() {
    std::lock_guard lock(PhGpuServer::renderMutex());
    scene.updateContent();
  }
  // Empty where there is none.
  Picture picture() {
    update();
    PhScene3dRenderer renderer;
    renderer.setSize(kSize, kSize);
    renderer.postProcess().setToneMapping(PhToneMapping::None);
    renderer.postProcess().setFxaaEnabled(false);
    Picture picture;
    if (!renderer.render(scene) || !renderer.image())
      return picture;
    for (int y = 0; y < kSize; ++y)
      for (int x = 0; x < kSize; ++x)
        picture.push_back(renderer.image()->getPixel(x, y));
    return picture;
  }
};

// The share of the pixels that are clearly another colour.
double apart(const Picture &a, const Picture &b) {
  if (a.size() != b.size() || a.empty())
    return 1.0;
  size_t others = 0;
  for (size_t i = 0; i < a.size(); ++i)
    others += std::abs(a[i].r - b[i].r) + std::abs(a[i].g - b[i].g) +
                          std::abs(a[i].b - b[i].b) >
                      0.1f
                  ? 1
                  : 0;
  return double(others) / double(a.size());
}

void expectNear(const Eigen::Matrix4f &a, const Eigen::Matrix4f &b,
                float within = 1e-4f) {
  EXPECT_LT((a - b).cwiseAbs().maxCoeff(), within) << a << "\n--\n" << b;
}

} // namespace

// A matrix taken apart and put together again is the same, mirrored or not.
TEST_F(PhCopyPosesTest, AJointIsKeptWhole) {
  for (const float mirrored : {1.0f, -1.0f}) {
    Eigen::Affine3f at =
        Eigen::Translation3f(1.0f, 2.0f, 3.0f) *
        Eigen::AngleAxisf(2.5f, Eigen::Vector3f(1, 2, -1).normalized()) *
        Eigen::Scaling(0.5f * mirrored, 2.0f, 1.5f);
    at.linear()(0, 1) += 0.2f;
    PhBakedPoses poses;
    poses.joints = 1;
    poses.clips = {{0, 1, 0.0}};
    poses.frames = {PhBakedPoses::Joint::of(at.matrix())};
    poses.binds = {PhMatrix4f::Identity()};
    poses.influences.resize(1);
    const auto palette =
        PhCopyPoses::paletteOf(poses, PhPoseMix{PhPosePlay{0, 0.0, 1.0f}});
    ASSERT_EQ(palette.size(), 1u);
    expectNear(palette[0], at.matrix());
  }
}

// The model is not touched, the way it went comes off, and how fast it went is
// known.
TEST_F(PhCopyPosesTest, BakingLeavesTheModelAndStaysInPlace) {
  PhScene3d scene;
  Man man(*scene.rootNode(), "Man", {1.0f, 1.0f, 1.0f, 1.0f});
  man.top->transform().setPosition({5.0f, 0.0f, 0.0f});
  const PhMatrix4f before = man.spine->worldMatrix();
  const PhPoseBaker3d baker(*man.top, {bow(60.0f, 1.5f)->allClips()});
  expectNear(man.spine->worldMatrix().toEigen(), before.toEigen(), 1e-7f);
  ASSERT_EQ(baker.clips().size(), 1u);
  EXPECT_NEAR(baker.clips()[0].length, 1.0, 1e-9);
  EXPECT_NEAR(baker.clips()[0].speed, 1.5f, 1e-3f);

  const auto poses = baker.bake(*man.body);
  ASSERT_TRUE(poses);
  EXPECT_EQ(poses->joints, 2u);
  const auto half =
      PhCopyPoses::paletteOf(*poses, PhPoseMix{PhPosePlay{0, 0.5, 1.0f}});
  Eigen::Affine3f wanted = Eigen::Translation3f(0.0f, 1.0f, 0.0f) *
                           Eigen::AngleAxisf(std::numbers::pi_v<float> / 3.0f,
                                             Eigen::Vector3f::UnitZ()) *
                           Eigen::Translation3f(0.0f, -1.0f, 0.0f);
  expectNear(half[0], Eigen::Matrix4f::Identity(), 1e-3f);
  expectNear(half[1], wanted.matrix(), 2e-3f);
  // As far as it bows, and no further.
  EXPECT_NEAR(poses->bounds.min.y(), 0.0f, 1e-3f);
  EXPECT_LT(poses->bounds.min.x(), -0.9f);
  EXPECT_LT(poses->bounds.max.x(), 0.25f);
  // The hat goes as one.
  const auto hat = baker.bake(*man.hat);
  ASSERT_TRUE(hat);
  EXPECT_EQ(hat->joints, 1u);
}

// Halfway between two poses a joint is where it was in both, not pulled in.
TEST_F(PhCopyPosesTest, AMixKeepsLimbsAsLongAndAsThick) {
  PhScene3d scene;
  Man man(*scene.rootNode(), "Man", {1.0f, 1.0f, 1.0f, 1.0f});
  const PhPoseBaker3d baker(
      *man.top, {bow(80.0f)->allClips()[0], bow(-80.0f)->allClips()[0]});
  const auto poses = baker.bake(*man.body);
  ASSERT_TRUE(poses);
  const auto mixed = PhCopyPoses::paletteOf(
      *poses, PhPoseMix{PhPosePlay{0, 0.5, 0.5f}, PhPosePlay{1, 0.5, 0.5f}});
  expectNear(mixed[1], Eigen::Matrix4f::Identity(), 1e-3f);
}

// The same picture, shadows too, as three of the model in those places at
// those moments.
TEST_F(PhCopyPosesTest, LooksLikeTheModelItself) {
  const PhColor blue(0.2f, 0.3f, 0.9f, 1.0f);
  const auto clip = bow(70.0f);
  Stage crowd;
  Man model(*crowd.models, "Man", blue);
  model.animation->setClip(PhRef<PhAnimationResource>(clip));
  crowd.copy();
  crowd.plays->setSpread(0.7f);
  crowd.plays->setSeed(3);
  crowd.plays->setTime(0.3);
  const Picture posed = crowd.picture();
  if (posed.empty())
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_EQ(crowd.copies->posing(), PhCopyPosing::Posed)
      << crowd.plays->status().message;
  EXPECT_EQ(crowd.copies->copyCount(), 3);

  Stage one;
  Stage still;
  const PhPosedClip told{true, 1.0, 0.0f};
  std::vector<double> times;
  for (uint32_t i = 0; i < 3; ++i) {
    const double time = crowd.plays->mixOf(i, {&told, 1})[0].time;
    times.push_back(time);
    for (Stage *stage : {&one, &still}) {
      Man man(*stage->scene.rootNode(), "Man" + std::to_string(i), blue);
      man.top->transform().setPosition({-2.0f + 2.0f * float(i), 0.0f, 0.0f});
      if (stage == &still)
        continue;
      const float share = float(time < 0.5 ? time * 2.0 : 2.0 - time * 2.0);
      man.spine->transform().setRotation(
          about(PhVector3f::UnitZ(), 70.0f * share));
    }
  }
  EXPECT_GT(std::abs(times[0] - times[1]), 0.02);
  const Picture wanted = one.picture();
  EXPECT_LT(apart(posed, wanted), 0.004);
  EXPECT_GT(apart(still.picture(), wanted), 0.02);

  // As time goes on, they go on.
  const uint64_t shadow = crowd.copies->depthSignature();
  crowd.plays->setTime(0.55);
  EXPECT_GT(apart(crowd.picture(), posed), 0.01);
  EXPECT_NE(crowd.copies->depthSignature(), shadow);
}

// Another renderer gets each bent as it is at that moment, where it stands.
TEST_F(PhCopyPosesTest, AShotHasEachAsItIsBent) {
  Stage crowd;
  Man model(*crowd.models, "Man", {0.2f, 0.3f, 0.9f, 1.0f});
  model.animation->setClip(PhRef<PhAnimationResource>(bow(90.0f)));
  crowd.copy();
  crowd.plays->setSpread(0.0f);
  crowd.plays->setTime(0.5);
  if (crowd.picture().empty())
    GTEST_SKIP() << "offscreen render unavailable";
  auto *camera = crowd.scene.rootNode()
                     ->findByPath("Camera")
                     ->getComponent<PhCameraComponent3d>();
  PhSceneShots3d shots;
  const PhSceneShot shot =
      shots.take(crowd.scene, *camera, camera->getViewProjectionMatrix(1.0f),
                 kSize, kSize, {});
  size_t bodies = 0, hats = 0;
  float stood = 0.0f;
  for (const auto &thing : shot.things) {
    if (thing.name != "Crowd")
      continue;
    ASSERT_TRUE(thing.mesh);
    ASSERT_EQ(thing.places.size(), 1u);
    PhVector3f low(1e9f, 1e9f, 1e9f), high(-1e9f, -1e9f, -1e9f);
    const auto *vertices = reinterpret_cast<const PhMesh3d::Vertex *>(
        thing.mesh->vertexData().data());
    for (uint32_t i = 0; i < thing.mesh->vertexCount(); ++i) {
      const Eigen::Vector4f at = thing.places[0].toWorld.toEigen() *
                                 vertices[i].position.toEigen().homogeneous();
      for (int axis = 0; axis < 3; ++axis) {
        low[axis] = std::min(low[axis], at[axis]);
        high[axis] = std::max(high[axis], at[axis]);
      }
    }
    if (low.y() > 0.1f) { // the hat, at the side
      ++hats;
      EXPECT_NEAR(high.y() - low.y(), 0.7f, 0.01f);
      EXPECT_NEAR(high.x() - low.x(), 0.2f, 0.01f);
    } else {
      ++bodies;
      stood += high.x();
      EXPECT_LT(high.y(), 1.4f);
      EXPECT_GT(high.x() - low.x(), 1.1f);
    }
  }
  EXPECT_EQ(bodies, 3u);
  EXPECT_EQ(hats, 3u);
  EXPECT_NEAR(stood, 3 * 0.2f, 0.1f); // at -2, 0 and 2
}

// What the CPU has for a copy is what the GPU drew: what is under the pointer.
TEST_F(PhCopyPosesTest, IsTouchedWhereItBends) {
  Stage crowd;
  Man model(*crowd.models, "Man", {0.2f, 0.3f, 0.9f, 1.0f});
  model.animation->setClip(PhRef<PhAnimationResource>(bow(90.0f)));
  crowd.copy();
  crowd.plays->setSpread(0.0f);
  crowd.plays->setTime(0.5);
  crowd.update();
  ASSERT_EQ(crowd.copies->posing(), PhCopyPosing::Posed);
  // Bowed by a right angle to -X: nothing is above, and the hat is at the side.
  const auto hit = [&](float x, float y) {
    return crowd.copies
        ->touch({PhVector3f(x, y, 5.0f), PhVector3f(0.0f, 0.0f, -1.0f)})
        .t;
  };
  EXPECT_LT(hit(0.0f, 1.9f), 0.0f);
  EXPECT_NEAR(hit(-1.1f, 1.0f), 4.65f, 0.05f); // the hat
  EXPECT_NEAR(hit(-0.7f, 1.0f), 4.8f, 0.05f);  // the chest
}

// An edit of the clip or of the model shows, and without clips they stand as
// the model does.
TEST_F(PhCopyPosesTest, FollowsEditsAndSaysWhatIsMissing) {
  Stage crowd;
  Man model(*crowd.models, "Man", {0.2f, 0.3f, 0.9f, 1.0f});
  crowd.copy();
  crowd.update();
  EXPECT_EQ(crowd.copies->posing(), PhCopyPosing::NoClips);
  EXPECT_EQ(crowd.copies->copyCount(), 3);

  const auto clip = bow(40.0f);
  crowd.plays->setClips({clip});
  crowd.plays->setSpread(0.0f);
  crowd.plays->setTime(0.5);
  crowd.update();
  EXPECT_EQ(crowd.copies->posing(), PhCopyPosing::Posed);
  const PhAABB before = *crowd.copies->extent();
  clip->setClip(*bow(90.0f)->clip());
  crowd.update();
  EXPECT_LT(crowd.copies->extent()->min.x(), before.min.x() - 0.1f);

  PhAnimationClip others;
  key(others, "Tail:position", "Vector3f", 0.0, PhVector3f(1.0f, 0.0f, 0.0f));
  auto stranger = std::make_shared<PhAnimationClipResource>();
  stranger->setClip(others);
  crowd.plays->setClips({stranger});
  crowd.update();
  EXPECT_EQ(crowd.copies->posing(), PhCopyPosing::NothingMoves);
  crowd.copies->setShapes(nullptr);
  crowd.update();
  EXPECT_EQ(crowd.copies->posing(), PhCopyPosing::NoModel);
}
