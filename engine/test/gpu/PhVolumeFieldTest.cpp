#include <PhEngine.hpp>
#include <core/PhByteArray.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPointCloud.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <core/PhShowClock.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhCollisionShapeResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhPointCloudResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/3d/PhVolumeMaterialResource.hpp>
#include <resource/particle/PhParticleResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhFieldEmitterComponent3d.hpp>
#include <scene/3d/components/PhFogComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhParticleComponent3d.hpp>
#include <scene/3d/components/PhParticleForceComponent3d.hpp>
#include <scene/3d/components/PhPointCloudRendererComponent3d.hpp>
#include <scene/3d/components/PhProjectorComponent3d.hpp>
#include <scene/3d/components/PhVolumeFieldComponent3d.hpp>
#include <scene/3d/components/physics/PhColliderComponent3d.hpp>
#include <serialization/PhArchive.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <numbers>
#include <optional>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// Smoke in a scene, by the picture it makes.
namespace {

constexpr int kSize = 128;
constexpr double kFrame = 1.0 / 30.0;

class PhVolumeField : public ::testing::Test {
protected:
  static bool _engineReady;
  static void SetUpTestSuite() {
    _engineReady = PhEngine::instance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::instance().finalize();
  }

  PhScene3d scene;
  std::shared_ptr<PhCameraComponent3d> camera;
  std::shared_ptr<PhLightComponent3d> light;
  std::shared_ptr<PhVolumeFieldComponent3d> field;
  std::shared_ptr<PhFieldEmitterComponent3d> emitter;
  PhColor background{0.0f, 0.0f, 0.0f, 1.0f};
  double now = 0.0;

  // A box two metres wide, seen from the front, with an emitter in its middle.
  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    scene.setAmbientLight(PhColor(0.6f, 0.6f, 0.6f, 1.0f));
    auto *eye = add("Camera");
    camera = std::make_shared<PhCameraComponent3d>();
    eye->addComponent(camera);
    eye->transform().setPosition({0.0f, 0.0f, 4.0f});
    eye->transform().lookAt(PhVector3f::Zero());
    camera->setPerspective(45.0f, 0.1f, 100.0f);
    camera->setResolution({kSize, kSize});
    scene.setRuntimeCamera(camera.get());
    // Dark until a test wants it: a scene with none is given one.
    auto *sun = add("Sun");
    sun->transform().setPosition({5.0f, 0.0f, 0.0f});
    sun->transform().lookAt(PhVector3f::Zero());
    light = std::make_shared<PhLightComponent3d>();
    light->setLightType(PhLightComponent3d::LightType::Directional);
    light->setColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    light->setCastShadows(true);
    sun->addComponent(light);
    field = std::make_shared<PhVolumeFieldComponent3d>();
    change(&PhVolumeSolver::Settings::cellSize, 1.0f / 16.0f);
    // Straight up, and alike on both sides.
    change(&PhVolumeSolver::Settings::turbulence, 0.0f);
    field->setEdgeSoftness(0.0f);
    add("Field")->addComponent(field);
    emitter = std::make_shared<PhFieldEmitterComponent3d>();
    add("Emitter")->addComponent(emitter);
    scene.load();
    scene.advanceContent(now);
  }

  template <typename V> void change(V PhVolumeSolver::Settings::*what, V to) {
    field->change(what, to, "test");
  }
  PhNode3d *add(const char *name) {
    return scene.rootNode()->addChild(std::make_unique<PhNode3d>(name));
  }
  PhNode3d *showBox(const PhVector3f &size, const PhVector3f &at) {
    auto *node = add("Mesh");
    auto shape = std::make_shared<PhMeshComponent3d>();
    shape->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeBoxGeometry(size.x(), size.y(), size.z()))));
    node->addComponent(std::move(shape));
    auto material = std::make_shared<PhUnlitMaterial3dResource>();
    material->setBaseColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterials({std::move(material)});
    node->addComponent(std::move(renderer));
    node->transform().setPosition(at);
    return node;
  }

  void run(double seconds) {
    for (const double end = now + seconds; now < end - 1e-6;) {
      now += kFrame;
      scene.advanceContent(now);
    }
  }

  // The box full of smoke that is as thick everywhere: `density` in it.
  void fill(float density) {
    emitter->setShape(PhFieldEmitterShape::Box);
    emitter->setBoxSize({20.0f, 20.0f, 20.0f});
    emitter->setSoftness(0.0f);
    emitter->setHeat(0.0f);
    emitter->setDensity(density);
    change(&PhVolumeSolver::Settings::fading, 0.0f);
    change(&PhVolumeSolver::Settings::closed, true);
    field->play();
    run(1.0);
    field->pause();
  }

  void look(const PhVolumeLook &look) {
    auto material = std::make_shared<PhVolumeMaterialResource>();
    material->setLook(look);
    field->setMaterial(PhRef<PhVolumeMaterialResource>(std::move(material)));
  }

  PhImage picture() {
    PhScene3dRenderer view;
    view.setSize(kSize, kSize);
    view.setClearColor(background);
    view.postProcess().setToneMapping(PhToneMapping::None);
    if (!view.render(scene) || !view.image())
      return {};
    const PhImage &drawn = *view.image();
    PhImage image(drawn.width(), drawn.height(), PhPixelFormat::RGBA8);
    std::memcpy(image.data(), drawn.data(),
                size_t(drawn.width()) * drawn.height() * 4);
    return image;
  }
};

bool PhVolumeField::_engineReady = false;

int at(const PhImage &image, int x, int y) {
  return image.data()[(size_t(y) * image.width() + x) * 4 + 1];
}
int middle(const PhImage &image) { return at(image, kSize / 2, kSize / 2); }

// How bright a picture is, and where on the whole, as parts of its sides from
// the top left.
struct Weight {
  double sum = 0.0, x = 0.0, y = 0.0;
};
Weight weigh(const PhImage &image) {
  Weight weight;
  for (int y = 0; y < image.height(); ++y)
    for (int x = 0; x < image.width(); ++x) {
      const double light = at(image, x, y);
      weight.sum += light;
      weight.x += light * x / image.width();
      weight.y += light * y / image.height();
    }
  weight.x /= std::max(weight.sum, 1.0);
  weight.y /= std::max(weight.sum, 1.0);
  return weight;
}

// Of the light behind it, as the picture says.
double through(int level) { return std::pow(level / 255.0, 2.2); }

std::vector<PhVolumeSolver::Cell> smokeOf(const PhVolumeFieldComponent3d &of) {
  return of.solver().readSmoke();
}
bool same(const std::vector<PhVolumeSolver::Cell> &a,
          const std::vector<PhVolumeSolver::Cell> &b) {
  return a.size() == b.size() && !a.empty() &&
         std::memcmp(a.data(), b.data(), a.size() * sizeof(a[0])) == 0;
}

} // namespace

TEST_F(PhVolumeField, RisesFromTheMiddle) {
  EXPECT_EQ(weigh(picture()).sum, 0.0) << "it does not play yet";
  field->play();
  run(0.4);
  const Weight early = weigh(picture());
  EXPECT_GT(early.sum, 1000.0);
  EXPECT_NEAR(early.x, 0.5, 0.02);
  run(1.2);
  const Weight late = weigh(picture());
  EXPECT_NEAR(late.x, 0.5, 0.02);
  EXPECT_LT(late.y, early.y - 0.05);
  field->stop();
  scene.advanceContent(now);
  EXPECT_EQ(weigh(picture()).sum, 0.0);
}

// Up is the world's, whichever way the box is turned.
TEST_F(PhVolumeField, RisesInABoxTurnedOver) {
  field->node()->transform().setRotation(
      PhQuaternionf(PhVector3f::UnitZ(), 3.14159265f));
  field->play();
  run(0.4);
  const Weight early = weigh(picture());
  run(1.2);
  EXPECT_LT(weigh(picture()).y, early.y - 0.05);
}

// It lets through what its thickness says: two metres of a density of 0.25
// that hides 2 a metre.
TEST_F(PhVolumeField, HidesAsMuchAsItIsThick) {
  background = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  camera->setOrthographic(-1.5f, 1.5f, -1.5f, 1.5f, 0.1f, 100.0f);
  field->setOpacity(2.0f);
  fill(0.25f);
  const double expected = std::exp(-2.0 * 0.25 * 2.0);
  PhImage image = picture();
  EXPECT_NEAR(through(middle(image)), expected, 0.01);
  EXPECT_EQ(at(image, 5, 5), 255) << "beside the box";
  // One a pixel stops at has fewer steps, not less smoke.
  field->setSteps(8);
  EXPECT_NEAR(through(middle(picture())), expected, 0.01);
  field->setSteps(128);
  camera->setPerspective(45.0f, 0.1f, 100.0f);
  EXPECT_NEAR(through(middle(picture())), expected, 0.01);
  // As large as the node makes it, and as hard to see through.
  field->node()->transform().setScale({1.3f, 1.3f, 1.3f});
  EXPECT_NEAR(through(middle(picture())), expected, 0.01);
  field->node()->transform().setScale({-1.0f, 1.0f, 1.0f});
  EXPECT_NEAR(through(middle(picture())), expected, 0.01) << "turned back";
  // From the middle of it there is half as much.
  field->node()->transform().setScale({1.0f, 1.0f, 1.0f});
  camera->node()->transform().setPosition({0.0f, 0.0f, 0.0f});
  EXPECT_NEAR(through(middle(picture())), std::exp(-2.0 * 0.25), 0.01);
}

// All the light there is comes from it alike: it cannot be brighter.
TEST_F(PhVolumeField, IsAsBrightAsTheLightAllRound) {
  scene.setAmbientLight(PhColor(0.5f, 0.5f, 0.5f, 1.0f));
  field->setOpacity(50.0f);
  fill(1.0f);
  EXPECT_NEAR(through(middle(picture())), 0.5, 0.02);
}

TEST_F(PhVolumeField, IsBehindAndBeforeWhatIsThere) {
  field->setOpacity(2.0f);
  fill(0.25f);
  const double alone = through(middle(picture()));
  EXPECT_GT(alone, 0.2);
  // The meshes are black: what is seen before them is smoke.
  auto *wall = showBox({3.0f, 3.0f, 0.02f}, {0.0f, 0.0f, 1.5f});
  EXPECT_EQ(middle(picture()), 0) << "all behind it";
  wall->transform().setPosition({0.0f, 0.0f, -1.5f});
  EXPECT_NEAR(through(middle(picture())), alone, 0.01) << "all before it";
  wall->transform().setPosition({0.0f, 0.0f, 0.0f});
  const double half = (1.0 - std::exp(-0.5)) / (1.0 - std::exp(-1.0));
  EXPECT_NEAR(through(middle(picture())), alone * half, 0.01);
}

TEST_F(PhVolumeField, StandsInShadowsAndInItsOwn) {
  scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  light->setColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  light->setIntensity(2.0f);
  field->setOpacity(4.0f);
  fill(1.0f);
  const PhImage lit = picture();
  const int row = kSize / 2, near = kSize * 3 / 16, far = kSize * 13 / 16;
  EXPECT_GT(at(lit, near, row), 60);
  EXPECT_GT(at(lit, near, row), 2 * at(lit, far, row)) << "+X is on the left";
  // A wall between the sun and its lower half.
  showBox({0.1f, 4.0f, 4.0f}, {2.0f, -2.0f, 0.0f});
  const PhImage shaded = picture();
  EXPECT_LT(at(shaded, near, kSize * 3 / 4), 5);
  EXPECT_GT(at(shaded, near, kSize * 5 / 16),
            at(lit, near, kSize * 5 / 16) * 9 / 10);
}

namespace {

// A floor two metres below the smoke, seen by a camera that does not see the
// smoke.
class PhSmokeShadow : public PhVolumeField {
protected:
  PhNode3d *floor = nullptr;

  void SetUp() override {
    PhVolumeField::SetUp();
    if (IsSkipped())
      return;
    scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    field->node()->setLayer(2);
    camera->setCullingMask(~2u);
    camera->node()->transform().setPosition({0.0f, 4.0f, 6.0f});
    camera->node()->transform().lookAt({0.0f, -2.0f, 0.0f});
    floor = showBox({12.0f, 0.02f, 12.0f}, {0.0f, -2.0f, 0.0f});
    auto material = std::make_shared<PhPbrMaterial3dResource>();
    material->setBaseColor(PhColor(0.9f, 0.9f, 0.9f, 1.0f));
    material->setSpecularWeight(0.0f);
    floor->getComponent<PhMeshRendererComponent3d>()->setMaterials(
        {std::move(material)});
    shine(PhLightComponent3d::LightType::Directional, 1.0f);
  }

  // Straight down, from three metres above the middle.
  void shine(PhLightComponent3d::LightType type, float intensity) {
    light->setLightType(type);
    light->setColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    light->setIntensity(intensity);
    light->setRange(40.0f);
    light->setSpotAngle(80.0f);
    light->setAreaWidth(0.1f);
    light->setAreaHeight(0.1f);
    light->node()->transform().setPosition({0.0f, 3.0f, 0.0f});
    light->node()->transform().setRotation(
        PhQuaternionf(PhVector3f::UnitX(), 1.5707963f));
  }

  int levelAt(const PhImage &image, const PhVector3f &place) const {
    const Eigen::Vector4f clip = camera->viewProjectionMatrix().toEigen() *
                                 place.toEigen().homogeneous();
    return at(image, int((clip.x() / clip.w() * 0.5f + 0.5f) * kSize),
              int((0.5f - clip.y() / clip.w() * 0.5f) * kSize));
  }

  // What of the light gets past the smoke, or past what `casts` lets cast a
  // shadow, to places on the floor.
  std::vector<double> past(const std::vector<PhVector3f> &places,
                           const std::function<void(bool)> &casts = {}) {
    const auto let = [&](bool cast) {
      casts ? casts(cast) : field->setCastShadows(cast);
    };
    const PhImage with = picture();
    let(false);
    const PhImage without = picture();
    let(true);
    std::vector<double> parts;
    for (const PhVector3f &place : places) {
      const int lit = levelAt(without, place);
      EXPECT_GT(lit, 90) << "it is lit";
      EXPECT_LT(lit, 250) << "and not all white";
      parts.push_back(through(levelAt(with, place)) / through(lit));
    }
    return parts;
  }

  // Another box of smoke, that the camera does not see, for `fill` to fill too.
  std::shared_ptr<PhVolumeFieldComponent3d> addSmoke(float opacity,
                                                     const PhVector3f &at) {
    auto other = std::make_shared<PhVolumeFieldComponent3d>();
    other->change(&PhVolumeSolver::Settings::cellSize, 1.0f / 16.0f, "test");
    other->change(&PhVolumeSolver::Settings::fading, 0.0f, "test");
    other->change(&PhVolumeSolver::Settings::closed, true, "test");
    other->setEdgeSoftness(0.0f);
    other->setOpacity(opacity);
    auto *node = add("Other");
    node->setLayer(2);
    node->transform().setPosition(at);
    node->addComponent(other);
    other->play();
    return other;
  }

  // One square bit of dust, a metre large, that hides half.
  static PhParticleSettings dust() {
    PhParticleSettings dust;
    dust.rate = 0.0f;
    dust.burst = 1;
    dust.lifetime = PhVector2f(100.0f, 100.0f);
    dust.shape = PhParticleShape::Point;
    dust.speed = PhVector2f(0.0f, 0.0f);
    dust.size = PhVector2f(1.0f, 1.0f);
    dust.color = dust.colorTo = PhColor(1.0f, 1.0f, 1.0f, 0.5f);
    dust.colorOverLife = PhGradient();
    dust.blend = PhParticleBlend::Alpha;
    return dust;
  }
  // Out of the camera's sight unless it `isSeen`.
  std::shared_ptr<PhParticleComponent3d>
  addParticles(const PhParticleSettings &settings, const PhVector3f &at,
               bool isSeen = false) {
    auto resource = std::make_shared<PhParticleResource>();
    resource->setSettings(settings);
    PhImage white(4, 4, PhPixelFormat::RGBA8);
    std::memset(white.data(), 255, 4 * 4 * 4);
    auto picture = std::make_shared<PhImageTextureResource>();
    picture->setImage(std::make_shared<PhImage>(std::move(white)));
    picture->prepareGpuResources();
    resource->setTexture(PhRef<PhTextureResource>(std::move(picture)));
    auto particles = std::make_shared<PhParticleComponent3d>();
    particles->setParticles(PhRef<PhParticleResource>(std::move(resource)));
    auto *node = add("Dust");
    if (!isSeen)
      node->setLayer(2);
    node->addComponent(particles);
    node->transform().setPosition(at);
    particles->seek(0.5);
    scene.advanceContent(now);
    return particles;
  }
};

} // namespace

// Two metres of a density of 0.25 that hides 2 a metre, and nothing beside it
// or of what is before it.
TEST_F(PhSmokeShadow, IsAsDeepAsTheSmokeIsThick) {
  field->setOpacity(2.0f);
  fill(0.25f);
  auto parts = past({{0, -2, 0}, {-0.8f, -2, 0.8f}, {1.4f, -2, 0}});
  EXPECT_NEAR(parts[0], std::exp(-1.0), 0.02);
  EXPECT_NEAR(parts[1], std::exp(-1.0), 0.02);
  EXPECT_NEAR(parts[2], 1.0, 0.01);
  // In the middle of it, a quarter down, and above it.
  for (const auto &[height, thick] :
       {std::pair(0.0f, 0.5), std::pair(0.6f, 0.2), std::pair(1.5f, 0.0)}) {
    floor->transform().setPosition({0.0f, height - 0.01f, 0.0f});
    EXPECT_NEAR(past({{0, height, 0}})[0], std::exp(-thick), 0.02) << height;
  }
  floor->transform().setPosition({0.0f, -2.0f, 0.0f});
  // Stretched, it hides as much as before.
  field->node()->transform().setScale({1.0f, 1.5f, 1.0f});
  EXPECT_NEAR(past({{0, -2, 0}})[0], std::exp(-1.0), 0.02);
  // Turned a quarter about, it is as it was.
  field->node()->transform().setScale({1.0f, 1.0f, 1.0f});
  field->node()->transform().setRotation(
      PhQuaternionf(PhVector3f::UnitZ(), 1.5707963f));
  EXPECT_NEAR(past({{0, -2, 0}})[0], std::exp(-1.0), 0.02);
}

// Whichever kind of light it is, and on the side that the smoke is on.
TEST_F(PhSmokeShadow, IsOfEveryKindOfLight) {
  using Type = PhLightComponent3d::LightType;
  change(&PhVolumeSolver::Settings::size, PhVector3f(1.0f, 1.0f, 1.0f));
  field->node()->transform().setPosition({0.8f, 0.0f, 0.5f});
  field->setOpacity(4.0f);
  fill(0.25f);
  for (const Type type : {Type::Directional, Type::Spot, Type::Point,
                          Type::Rectangle, Type::Disk}) {
    SCOPED_TRACE(int(type));
    const bool isSun = type == Type::Directional;
    shine(type, isSun ? 1.0f : 25.0f);
    const float x = isSun ? 0.8f : 0.8f * 5 / 3,
                z = isSun ? 0.5f : 0.5f * 5 / 3;
    const double metres = isSun ? 1.0 : std::hypot(x, 5.0, z) / 5.0;
    const auto parts = past({{x, -2, z}, {-x, -2, z}, {x, -2, -z}});
    EXPECT_NEAR(parts[0], std::exp(-metres), 0.03);
    EXPECT_NEAR(parts[1], 1.0, 0.01);
    EXPECT_NEAR(parts[2], 1.0, 0.01);
  }
  // It is all round a lamp that hangs in it.
  shine(Type::Point, 4.0f);
  light->node()->transform().setPosition({0.8f, 0.0f, 0.5f});
  EXPECT_NEAR(past({{0.8f, -2, 0.5f}})[0], std::exp(-0.5), 0.03);
  light->setCastShadows(false);
  EXPECT_NEAR(past({{0.8f, -2, 0.5f}})[0], 1.0, 0.01) << "it casts none";
}

TEST_F(PhSmokeShadow, IsOfAProjector) {
  light->setColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  change(&PhVolumeSolver::Settings::size, PhVector3f(1.0f, 1.0f, 1.0f));
  field->node()->transform().setPosition({0.8f, 0.0f, 0.5f});
  field->setOpacity(4.0f);
  fill(0.25f);
  auto *node = add("Projector");
  node->transform().setPosition({0.0f, 3.0f, 0.0f});
  node->transform().setRotation(PhQuaternionf(PhVector3f::UnitX(), 1.5707963f));
  auto projector = std::make_shared<PhProjectorComponent3d>();
  projector->setPerspective(60.0f, 0.1f, 50.0f);
  projector->setResolution({256, 256});
  projector->setIntensity(25.0f);
  projector->setShadingMode(PhProjectorComponent3d::ShadingMode::Light);
  node->addComponent(projector);
  const float x = 4.0f / 3.0f, z = 2.5f / 3.0f;
  const auto parts = past({{x, -2, z}, {-x, -2, z}, {x, -2, -z}});
  EXPECT_NEAR(parts[0], std::exp(-std::hypot(x, 5.0, z) / 5.0), 0.03);
  EXPECT_NEAR(parts[1], 1.0, 0.01);
  EXPECT_NEAR(parts[2], 1.0, 0.01);
}

// One behind another, they hide what both do.
TEST_F(PhSmokeShadow, AddsUp) {
  field->setOpacity(2.0f);
  const auto other = addSmoke(1.0f, {1.0f, 2.2f, 0.0f});
  light->node()->transform().setPosition({0.0f, 8.0f, 0.0f});
  emitter->node()->transform().setPosition({0.0f, 1.0f, 0.0f});
  fill(0.25f);
  other->pause();
  const auto parts = past({{0.5f, -2, 0}, {-0.5f, -2, 0}});
  // `past` takes the first one's away alone.
  EXPECT_NEAR(parts[0], std::exp(-1.0), 0.02);
  EXPECT_NEAR(parts[1], std::exp(-1.0), 0.02);
  const int both = levelAt(picture(), {0.5f, -2, 0});
  other->setCastShadows(false);
  const int one = levelAt(picture(), {0.5f, -2, 0});
  EXPECT_NEAR(through(both) / through(one), std::exp(-0.5), 0.03);
}

// Of what it is in when it moves on, and gone with it.
TEST_F(PhSmokeShadow, MovesWithTheSmoke) {
  field->setOpacity(8.0f);
  fill(1.0f);
  const PhVector3f here{0, -2, 0}, there{2.5f, -2, 0};
  auto parts = past({here, there});
  EXPECT_LT(parts[0], 0.01);
  EXPECT_NEAR(parts[1], 1.0, 0.01);
  field->node()->transform().setPosition({2.5f, 0.0f, 0.0f});
  parts = past({here, there});
  EXPECT_NEAR(parts[0], 1.0, 0.01);
  EXPECT_LT(parts[1], 0.01);
  field->stop();
  scene.advanceContent(now);
  parts = past({here, there});
  EXPECT_NEAR(parts[1], 1.0, 0.01);
}

// Dust below the smoke is as dark as the floor there.
TEST_F(PhSmokeShadow, IsOnParticles) {
  field->setOpacity(2.0f);
  fill(0.25f);
  PhParticleSettings dust;
  dust.rate = 0.0f;
  dust.burst = 1;
  dust.lifetime = PhVector2f(100.0f, 100.0f);
  dust.shape = PhParticleShape::Point;
  dust.speed = PhVector2f(0.0f, 0.0f);
  dust.size = PhVector2f(1.0f, 1.0f);
  dust.colorOverLife = PhGradient();
  dust.blend = PhParticleBlend::Alpha;
  dust.lighting = 1.0f;
  auto resource = std::make_shared<PhParticleResource>();
  resource->setSettings(dust);
  auto particles = std::make_shared<PhParticleComponent3d>();
  particles->setParticles(PhRef<PhParticleResource>(resource));
  auto *node = add("Dust");
  node->addComponent(particles);
  node->transform().setPosition({0.0f, -1.3f, 0.0f});
  particles->seek(0.5);
  scene.advanceContent(now);
  shine(PhLightComponent3d::LightType::Directional, 2.0f);
  floor->setActive(false);
  // For the sun's map to be as large.
  showBox({12.0f, 0.02f, 12.0f}, {0.0f, -2.0f, 0.0f});
  EXPECT_NEAR(past({{0.0f, -1.3f, 0.0f}})[0], std::exp(-1.0), 0.02);
}

// Dust that covers what is behind it by half lets half of the light by.
TEST_F(PhSmokeShadow, IsOfParticlesToo) {
  using Type = PhLightComponent3d::LightType;
  const auto dusty = addParticles(dust(), {0.8f, 0.0f, 0.5f});
  const auto casts = [&](bool cast) { dusty->setCastShadows(cast); };
  for (const Type type : {Type::Directional, Type::Spot, Type::Point,
                          Type::Rectangle, Type::Disk}) {
    SCOPED_TRACE(int(type));
    const bool isSun = type == Type::Directional;
    shine(type, isSun ? 1.0f : 25.0f);
    const float x = isSun ? 0.8f : 0.8f * 5 / 3,
                z = isSun ? 0.5f : 0.5f * 5 / 3;
    const auto parts = past({{x, -2, z}, {-x, -2, z}, {x, -2, -z}}, casts);
    EXPECT_NEAR(parts[0], 0.5, 0.02);
    EXPECT_NEAR(parts[1], 1.0, 0.01);
    EXPECT_NEAR(parts[2], 1.0, 0.01);
  }
  shine(Type::Directional, 1.0f);
  // It is as thick as it is wide: in its middle, and above it.
  floor->transform().setPosition({0.0f, -0.01f, 0.0f});
  EXPECT_NEAR(past({{0.8f, 0, 0.5f}}, casts)[0], std::sqrt(0.5), 0.02);
  floor->transform().setPosition({0.0f, 0.69f, 0.0f});
  EXPECT_NEAR(past({{0.8f, 0.7f, 0.5f}}, casts)[0], 1.0, 0.01);
  floor->transform().setPosition({0.0f, -2.0f, 0.0f});
  // Above all things, too, and two of them.
  dusty->node()->transform().setPosition({0.8f, 30.0f, 0.5f});
  EXPECT_NEAR(past({{0.8f, -2, 0.5f}}, casts)[0], 0.5, 0.02);
  const auto other = addParticles(dust(), {0.8f, 3.0f, 0.5f});
  EXPECT_NEAR(past({{0.8f, -2, 0.5f}},
                   [&](bool cast) {
                     casts(cast);
                     other->setCastShadows(cast);
                   })[0],
              0.25, 0.02);
  // Sparks hide nothing.
  PhParticleSettings sparks = dust();
  sparks.blend = PhParticleBlend::Additive;
  dusty->particles()->setSettings(sparks);
  scene.advanceContent(now);
  EXPECT_NEAR(past({{0.8f, -2, 0.5f}}, casts)[0], 1.0, 0.01);
}

// One is dark by what is before it, not by itself.
TEST_F(PhSmokeShadow, IsOfOneParticleOnAnother) {
  shine(PhLightComponent3d::LightType::Directional, 2.0f);
  PhParticleSettings lit = dust();
  lit.color = lit.colorTo = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  lit.lighting = 1.0f;
  const auto below = addParticles(lit, {0.0f, -1.0f, 0.0f}, true);
  const PhVector3f there{0.0f, -1.0f, 0.0f};
  EXPECT_NEAR(past({there}, [&](bool cast) { below->setCastShadows(cast); })[0],
              1.0, 0.01);
  const auto above = addParticles(dust(), {0.0f, 1.0f, 0.0f});
  // From the one's top at 1.5 to the other's foot at -1.5 are four parts. What
  // counts for the other is up to a part before its own top: the first of them,
  // which has three quarters of the one, and two thirds of the next.
  EXPECT_NEAR(past({there}, [&](bool cast) { above->setCastShadows(cast); })[0],
              std::pow(0.5, 0.75 + 0.25 * 2.0 / 3.0), 0.02);
}

TEST_F(PhSmokeShadow, IsOfTheBandsOfParticles) {
  for (const bool ribbon : {false, true}) {
    PhParticleSettings bands = dust();
    bands.color = bands.colorTo = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
    bands.spread = 0.0f;
    bands.speed = PhVector2f(4.0f, 4.0f);
    bands.size = PhVector2f(0.4f, 0.4f);
    if (ribbon) {
      bands.facing = PhParticleFacing::Ribbon;
      bands.rate = 20.0f;
      bands.burst = 0;
    } else {
      bands.trail = 0.4f;
      bands.trailWidth = 1.0f;
    }
    const auto particles = addParticles(bands, {-1.0f, 0.0f, 0.0f});
    // They go along +X.
    particles->node()->transform().setRotation(
        PhQuaternionf(PhVector3f::UnitZ(), -std::numbers::pi_v<float> / 2.0f));
    particles->seek(0.45);
    scene.advanceContent(now);
    // The first is at 0.8 by now; half a metre behind it is only its band.
    const auto parts = past({{0.3f, -2, 0}, {0.3f, -2, 1.0f}}, [&](bool cast) {
      particles->setCastShadows(cast);
    });
    EXPECT_LT(parts[0], 0.8) << ribbon;
    EXPECT_NEAR(parts[1], 1.0, 0.01) << ribbon;
    particles->node()->setActive(false);
  }
}

// Smoke is darker below dust.
TEST_F(PhSmokeShadow, IsOfParticlesOnSmoke) {
  field->node()->setLayer(1);
  field->setOpacity(8.0f);
  fill(1.0f);
  floor->setActive(false);
  showBox({12.0f, 0.02f, 12.0f}, {0.0f, -3.0f, 0.0f});
  PhParticleSettings wide = dust();
  wide.size = PhVector2f(6.0f, 6.0f);
  const auto above = addParticles(wide, {0.0f, 5.0f, 0.0f});
  EXPECT_NEAR(past({{0.0f, 1.0f, 0.0f}},
                   [&](bool cast) { above->setCastShadows(cast); })[0],
              0.5, 0.04);
}

TEST_F(PhSmokeShadow, IsOfOneSmokeOnAnother) {
  field->node()->setLayer(1);
  field->setOpacity(32.0f);
  floor->setActive(false);
  showBox({12.0f, 0.02f, 12.0f}, {0.0f, -4.0f, 0.0f});
  light->node()->transform().setPosition({0.0f, 8.0f, 0.0f});
  // Two metres of what hides a quarter a metre, over a half of it.
  const auto other = addSmoke(1.0f, {1.0f, 2.4f, 0.0f});
  fill(0.25f);
  other->pause();
  const auto cast = [&](bool cast) { other->setCastShadows(cast); };
  const std::vector<PhVector3f> top{{0.5f, 1.0f, 0.0f}, {-0.5f, 1.0f, 0.0f}};
  auto parts = past(top, cast);
  EXPECT_NEAR(parts[0], std::exp(-0.5), 0.02);
  EXPECT_NEAR(parts[1], 1.0, 0.01) << "beside it";
  // What it does to itself is no more than it was.
  EXPECT_NEAR(past(top)[0], 1.0, 0.01);
  // Not of what is behind it, or behind the lamp.
  PhTransformf &place = other->node()->transform();
  place.setPosition({1.0f, -2.4f, 0.0f});
  EXPECT_NEAR(past(top, cast)[0], 1.0, 0.01);
  place.setPosition({0.0f, 2.4f, 0.0f});
  shine(PhLightComponent3d::LightType::Point, 12.0f);
  light->node()->transform().setPosition({0.0f, 3.5f, 0.0f});
  EXPECT_NEAR(past({{0.0f, 1.0f, 0.0f}}, cast)[0], std::exp(-0.5), 0.02);
  light->node()->transform().setPosition({0.0f, 2.4f, 0.0f});
  EXPECT_NEAR(past({{0.0f, 1.0f, 0.0f}}, cast)[0], std::exp(-0.25), 0.02)
      << "in the middle of it";
  // Nor for a light that is none of its business.
  light->setAffects(1);
  EXPECT_NEAR(past({{0.0f, 1.0f, 0.0f}}, cast)[0], 1.0, 0.01);
}

// The light that air sends to the eye is less past smoke, too.
TEST_F(PhSmokeShadow, IsInTheAir) {
  floor->setActive(false);
  auto fog = std::make_shared<PhFogComponent3d>();
  fog->setDensity(0.05f);
  fog->setColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  fog->setShafts(1.0f);
  add("Fog")->addComponent(fog);
  camera->node()->transform().setPosition({0.0f, -3.0f, 3.0f});
  camera->node()->transform().lookAt({0.0f, -3.0f, 0.0f});
  // Black, and beside the sun's light.
  showBox({12.0f, 4.0f, 0.02f}, {0.0f, -3.0f, -1.5f});
  // For the sun's map to be as large.
  showBox({12.0f, 0.02f, 12.0f}, {0.0f, -7.0f, 0.0f});
  field->setOpacity(8.0f);
  fill(1.0f);
  const PhImage with = picture();
  field->setCastShadows(false);
  const PhImage without = picture();
  EXPECT_GT(at(without, kSize / 2, kSize / 2), 20);
  EXPECT_LT(at(without, kSize / 2, kSize / 2), 250);
  // At the side the way through the lit air is mostly past it.
  const auto left = [&](int x) {
    return double(at(with, x, kSize / 2)) / at(without, x, kSize / 2);
  };
  EXPECT_LT(left(kSize / 2), 0.8);
  EXPECT_GT(left(kSize / 10), 0.9);
}

TEST_F(PhVolumeField, IsTheSameAgainAfterAJump) {
  field->play();
  run(1.0);
  field->pause();
  scene.advanceContent(now);
  const auto played = smokeOf(*field);
  const double moment = field->position();
  run(0.2);
  EXPECT_TRUE(same(played, smokeOf(*field))) << "it is held";
  EXPECT_FALSE(field->hasLiveContent());
  for (const double before : {0.3, moment + 0.5}) {
    field->seek(before);
    run(1.0);
    EXPECT_FALSE(same(played, smokeOf(*field)));
    field->seek(moment);
    EXPECT_EQ(field->position(), moment);
    scene.advanceContent(now);
    EXPECT_TRUE(field->hasLiveContent()) << "there is more to work out";
    for (int i = 0; i < 100 && field->hasLiveContent(); ++i)
      scene.advanceContent(now);
    EXPECT_FALSE(field->hasLiveContent());
    EXPECT_TRUE(same(played, smokeOf(*field)));
  }
}

TEST_F(PhVolumeField, PlaysWithItsScene) {
  scene.start();
  EXPECT_TRUE(field->isPlaying());
  for (int i = 0; i < 15; ++i) {
    scene.update(kFrame);
    run(kFrame);
  }
  EXPECT_NEAR(field->position(), 15 * kFrame, 1e-6) << "once, not twice";
  EXPECT_GT(weigh(picture()).sum, 1000.0);
  scene.stop();
  EXPECT_FALSE(field->isPlaying());
  EXPECT_EQ(weigh(picture()).sum, 0.0);
}

// Pictures that come too slowly: it goes on from what there was time for.
TEST_F(PhVolumeField, LeavesStepsOutRatherThanFallBehind) {
  field->play();
  run(0.5);
  EXPECT_EQ(field->status().severity, PhSeverity::Ok)
      << field->status().message;
  for (int i = 0; i < 3; ++i)
    scene.advanceContent(now += 0.5);
  EXPECT_EQ(field->solver().behind(), 0u);
  EXPECT_EQ(field->status().severity, PhSeverity::Warning);
  run(1.5);
  EXPECT_EQ(field->status().severity, PhSeverity::Ok)
      << field->status().message;
}

TEST_F(PhVolumeField, SaysWhatIsMissing) {
  field->play();
  run(kFrame);
  EXPECT_EQ(field->status().severity, PhSeverity::Ok);
  emitter->node()->transform().setPosition({1.3f, 0.0f, 0.0f});
  run(kFrame);
  EXPECT_NE(field->status().message.find("Field Emitter"), std::string::npos);
  emitter->node()->transform().setPosition({1.1f, 0.0f, 0.0f});
  run(kFrame);
  EXPECT_EQ(field->status().severity, PhSeverity::Ok) << "part of it is in";
  field->setEmitterMask(2);
  run(kFrame);
  EXPECT_NE(field->status().message.find("Field Emitter"), std::string::npos);
  field->setEmitterMask(3);
  for (size_t i = 0; i < PhVolumeSolver::MaxSources; ++i)
    add("More")->addComponent(std::make_shared<PhFieldEmitterComponent3d>());
  run(kFrame);
  EXPECT_EQ(field->status().severity, PhSeverity::Warning);
}

// A field and an emitter each turned, scaled and moved.
TEST_F(PhVolumeField, AnEmitterIsWhereItsNodeIs) {
  const auto quarter = PhQuaternionf(PhVector3f::UnitZ(), 1.57079633f);
  auto *node = emitter->node();
  node->transform().setPosition({0.0f, 1.0f, 0.0f});
  node->transform().setRotation(quarter);
  node->transform().setScale({2.0f, 1.0f, 1.0f});
  emitter->setRadius(0.25f);
  emitter->setVelocity({3.0f, 0.0f, 0.0f});
  const PhTransformf twice({0.0f, 0.0f, 0.0f}, PhQuaternionf::Identity(),
                           {2.0f, 2.0f, 2.0f});
  const auto source = emitter->in(twice.toMatrix(), {2.0f, 2.0f, 2.0f});
  ASSERT_TRUE(source);
  EXPECT_NEAR(source->halfSize.x(), 0.5f, 1e-5f);
  EXPECT_NEAR(source->halfSize.y(), 0.25f, 1e-5f);
  // Its own x is the world's y, and a metre there half of one in the box.
  EXPECT_NEAR(source->velocity.x(), 0.0f, 1e-5f);
  EXPECT_NEAR(source->velocity.y(), 1.5f, 1e-5f);
  EXPECT_NEAR(source->matrix(1, 3), 0.5f, 1e-5f);
  // It reaches half a metre up, and a quarter to the side.
  const auto from = [&](const PhVector3f &at) {
    node->transform().setPosition(at);
    return bool(emitter->in(PhMatrix4f::Identity(), {2.0f, 2.0f, 2.0f}));
  };
  EXPECT_TRUE(from({0.0f, 1.45f, 0.0f}));
  EXPECT_FALSE(from({0.0f, 1.55f, 0.0f}));
  EXPECT_TRUE(from({1.2f, 0.0f, 0.0f}));
  EXPECT_FALSE(from({1.3f, 0.0f, 0.0f}));
}

// MSAA draws another way: the depth it stops at is taken before the picture.
TEST_F(PhVolumeField, IsTheSameWithMsaa) {
  fill(0.25f);
  showBox({3.0f, 0.5f, 0.02f}, PhVector3f::Zero());
  const PhImage expected = picture();
  camera->setAntiAliasing(PhCameraComponent3d::AntiAliasing::MSAA4x);
  const PhImage drawn = picture();
  ASSERT_GT(middle(expected), 60);
  int off = 0;
  for (int y = 0; y < kSize; ++y)
    for (int x = 0; x < kSize; ++x)
      off += std::abs(at(expected, x, y) - at(drawn, x, y)) > 3;
  // But for the edges of what is there.
  EXPECT_LT(off, 4 * kSize);
}

// Thick, it is where its face is: three metres into the air.
TEST_F(PhVolumeField, IsInTheFogAsFarAsItIsAway) {
  field->setOpacity(50.0f);
  fill(1.0f);
  const double clear = through(middle(picture()));
  auto fog = std::make_shared<PhFogComponent3d>();
  fog->setColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  fog->setDensity(0.2f);
  fog->setHeight(100.0f);
  fog->setStartDistance(0.0f);
  add("Fog")->addComponent(fog);
  EXPECT_NEAR(through(middle(picture())), clear * std::exp(-0.2 * 3.0), 0.01);
}

// Seen from the side of the sun and from the other one, a view after another:
// each has the light of its own.
TEST_F(PhVolumeField, IsLitTheSameInEveryView) {
  scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  light->setColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  fill(1.0f);
  const PhImage front = picture();
  camera->node()->transform().setPosition({0.0f, 0.0f, -4.0f});
  camera->node()->transform().lookAt(PhVector3f::Zero());
  const PhImage back = picture();
  const int row = kSize / 2;
  ASSERT_GT(at(front, kSize * 3 / 16, row), 40);
  for (const int x : {3, 6, 10, 13})
    EXPECT_NEAR(at(front, kSize * x / 16, row),
                at(back, kSize - 1 - kSize * x / 16, row), 4);
}

TEST_F(PhVolumeField, ScatteringBrightensWhatIsDeep) {
  scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  light->setColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  field->setOpacity(3.0f);
  fill(1.0f);
  const int row = kSize / 2, near = kSize * 3 / 16, far = kSize * 13 / 16;
  const PhImage dark = picture();
  look({.scattering = 1.0f});
  const PhImage bright = picture();
  EXPECT_GT(through(at(bright, far, row)), 2.0 * through(at(dark, far, row)));
  EXPECT_NEAR(through(at(bright, near, row)), through(at(dark, near, row)),
              0.35 * through(at(dark, near, row)));
}

TEST_F(PhVolumeField, ThinsOutTowardsTheSidesOfTheBox) {
  camera->setOrthographic(-1.5f, 1.5f, -1.5f, 1.5f, 0.1f, 100.0f);
  field->setOpacity(4.0f);
  fill(1.0f);
  // 0.95 and 0.5 metres from the middle.
  const int row = kSize / 2, side = int(kSize * (0.5 + 0.95 / 3.0)),
            within = int(kSize * (0.5 + 0.5 / 3.0));
  const PhImage hard = picture();
  field->setEdgeSoftness(0.4f);
  const PhImage soft = picture();
  EXPECT_GT(at(hard, side, row), 150);
  EXPECT_LT(at(soft, side, row), 40);
  EXPECT_NEAR(at(soft, within, row), at(hard, within, row), 3);
}

// Two metres of air that glows alike: as bright as those add up to.
TEST_F(PhVolumeField, WarmAirGlowsByItsWarmth) {
  scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  change(&PhVolumeSolver::Settings::cooling, 0.0f);
  fill(0.0f);
  emitter->setHeat(1.0f);
  field->play();
  run(0.5);
  field->pause();
  const auto flow = field->solver().readFlow();
  const auto cells = field->solver().grid().flow;
  const float heat =
      flow[(cells[2] / 2 * (cells[1] + 1) + cells[1] / 2) * (cells[0] + 1) +
           cells[0] / 2][3];
  ASSERT_GT(heat, 0.3f);
  PhVolumeLook fire;
  fire.flame = 0.4f;
  // As much light as it is hot.
  fire.flameColors = PhGradient({{0.0f, PhColor(1.0f, 1.0f, 1.0f, 0.0f)},
                                 {1.0f, PhColor(1.0f, 1.0f, 1.0f, 1.0f)}});
  fire.flameHeat = PhVector2f(0.0f, 2.0f * heat);
  EXPECT_EQ(middle(picture()), 0) << "no fire without a material";
  look(fire);
  EXPECT_NEAR(through(middle(picture())), 0.4 * 0.5 * 2.0, 0.02);
  // Too cool to glow.
  fire.flameHeat = PhVector2f(2.0f * heat, 3.0f * heat);
  look(fire);
  EXPECT_EQ(middle(picture()), 0);
}

// What is empty is passed by, which is not to be seen: from outside and inside,
// and where it glows with no smoke.
class PassesByOrNot : public PhVolumeFieldComponent3d {
public:
  bool passesBy = true;
  PhVolumeDraw drawnBox() const override {
    PhVolumeDraw draw = PhVolumeFieldComponent3d::drawnBox();
    EXPECT_NE(draw.gaps, nullptr);
    if (!passesBy)
      draw.gaps = nullptr;
    return draw;
  }
};

TEST_F(PhVolumeField, PassingByWhatIsEmptyIsNotSeen) {
  light->setColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  field->setEnabled(false);
  auto smoke = std::make_shared<PassesByOrNot>();
  field->node()->addComponent(smoke);
  emitter->setRadius(0.15f);
  emitter->node()->transform().setPosition({-0.5f, -0.7f, 0.2f});
  auto *other = add("Other");
  auto heat = std::make_shared<PhFieldEmitterComponent3d>();
  heat->setDensity(0.0f);
  heat->setHeat(3.0f);
  heat->setRadius(0.1f);
  other->addComponent(heat);
  other->transform().setPosition({0.6f, -0.5f, -0.3f});
  PhVolumeLook fire;
  fire.flame = 2.0f;
  fire.flameHeat = PhVector2f(0.02f, 1.0f);
  auto material = std::make_shared<PhVolumeMaterialResource>();
  smoke->change(&PhVolumeSolver::Settings::cellSize, 1.0f / 32.0f, "test");
  smoke->change(&PhVolumeSolver::Settings::onlyNearSmoke, true, "test");
  smoke->setMaterial(PhRef<PhVolumeMaterialResource>(material));
  smoke->setEdgeSoftness(0.1f);
  smoke->play();
  run(0.6);
  smoke->pause();
  for (const float detail : {0.0f, 0.5f})
    for (const PhVector3f &eye :
         {PhVector3f(0.0f, 0.0f, 4.0f), PhVector3f(3.0f, 2.0f, -1.0f),
          PhVector3f(0.2f, 0.9f, 0.4f)}) {
      fire.detail = detail;
      material->setLook(fire);
      camera->node()->transform().setPosition(eye);
      camera->node()->transform().lookAt({0.0f, -0.4f, 0.0f});
      std::array<PhImage, 2> pictures;
      for (const bool passes : {false, true}) {
        smoke->passesBy = passes;
        pictures[passes] = picture();
      }
      int off = 0, seen = 0;
      for (int y = 0; y < kSize; ++y)
        for (int x = 0; x < kSize; ++x) {
          off = std::max(
              off, std::abs(at(pictures[0], x, y) - at(pictures[1], x, y)));
          seen += at(pictures[0], x, y) > 20;
        }
      EXPECT_LE(off, 1) << eye.x() << " " << detail;
      EXPECT_GT(seen, 20) << eye.x() << " " << detail;
    }
}

// Lumps take of what is thin, leave what is thick, and move.
TEST_F(PhVolumeField, DetailBitesWhatIsThin) {
  camera->setOrthographic(-0.9f, 0.9f, -0.9f, 0.9f, 0.1f, 100.0f);
  field->setOpacity(1.0f);
  fill(1.0f);
  const PhImage plain = picture();
  look({.detail = 0.6f, .detailSpeed = 0.0f});
  const PhImage bitten = picture();
  EXPECT_LT(weigh(bitten).sum, weigh(plain).sum * 0.9);
  int least = 255, most = 0;
  for (int x = 0; x < kSize; ++x) {
    least = std::min(least, at(bitten, x, kSize / 2));
    most = std::max(most, at(bitten, x, kSize / 2));
  }
  EXPECT_GT(most - least, 15);
  EXPECT_EQ(weigh(picture()).sum, weigh(bitten).sum) << "it holds still";
  look({.detail = 0.6f, .detailSpeed = 0.3f});
  EXPECT_NE(weigh(picture()).sum, weigh(bitten).sum);
  look({.opacity = 100.0f, .detail = 0.6f});
  const double bittenThick = weigh(picture()).sum;
  look({.opacity = 100.0f});
  EXPECT_NEAR(bittenThick / weigh(picture()).sum, 1.0, 0.02);
}

TEST_F(PhVolumeField, TakesTheOpacityAndTintOfBoth) {
  field->setOpacity(2.0f);
  fill(0.25f);
  field->setTint(PhColor(0.5f, 0.5f, 0.5f, 1.0f));
  look({.opacity = 1.5f, .tint = PhColor(0.5f, 0.5f, 0.5f, 1.0f)});
  const PhImage both = picture();
  field->setMaterial({});
  field->setOpacity(3.0f);
  field->setTint(PhColor(0.25f, 0.25f, 0.25f, 1.0f));
  EXPECT_GT(middle(both), 10);
  EXPECT_NEAR(middle(picture()), middle(both), 1);
}

// The scene's colliders and forces are its own too, but for those of layers
// and groups it leaves out.
TEST_F(PhVolumeField, GoesRoundCollidersAndWithForces) {
  auto *ball = add("Ball");
  auto shape = std::make_shared<PhCollisionShapeResource>();
  shape->setShapeType(PhCollisionShapeType::Sphere);
  shape->setRadius(0.4f);
  auto collider = std::make_shared<PhColliderComponent3d>();
  collider->setShape(PhRef<PhCollisionShapeResource>(shape));
  ball->addComponent(collider);
  emitter->node()->transform().setPosition({0.0f, -0.7f, 0.0f});
  const auto inBall = [&] {
    const auto smoke = smokeOf(*field);
    const int n = int(field->solver().grid().smoke[0]);
    double sum = 0.0;
    for (int z = n / 2 - 2; z < n / 2 + 2; ++z)
      for (int y = n / 2 - 2; y < n / 2 + 2; ++y)
        for (int x = n / 2 - 2; x < n / 2 + 2; ++x)
          sum += smoke[size_t((z * n + y) * n + x)][3];
    return sum;
  };
  field->play();
  run(2.0);
  EXPECT_EQ(inBall(), 0.0);
  EXPECT_GT(weigh(picture()).sum, 1000.0);
  field->setCollisionMask(0);
  run(1.5);
  EXPECT_GT(inBall(), 0.1);

  field->stop();
  auto wind = std::make_shared<PhParticleForceComponent3d>();
  wind->change(&PhParticleForce::kind, PhParticleForceKind::Wind, "kind");
  wind->change(&PhParticleForce::area, PhFalloffArea::Everywhere, "area");
  wind->change(&PhParticleForce::strength, 1.0f, "strength");
  auto *blower = add("Wind");
  blower->addComponent(wind);
  // Its own up to the world's +X.
  blower->transform().setRotation(
      PhQuaternionf(PhVector3f::UnitZ(), -1.57079633f));
  field->play();
  run(1.0);
  EXPECT_LT(weigh(picture()).x, 0.42) << "+X is on the left";
  field->stop();
  field->setForceMask(0);
  field->play();
  run(1.0);
  EXPECT_NEAR(weigh(picture()).x, 0.5, 0.02);
}

// Off what another node shows, in place of the shape, wherever that is.
TEST_F(PhVolumeField, SmokeComesOffWhatANodeShows) {
  change(&PhVolumeSolver::Settings::lift, 0.0f);
  emitter->setHeat(0.0f);
  // Where on the whole the smoke is across the box, from -1 to 1; nothing
  // without any.
  const auto across = [&]() -> std::optional<double> {
    field->stop();
    field->play();
    run(0.5);
    const auto cells = smokeOf(*field);
    const size_t n = field->solver().grid().smoke[0];
    double sum = 0.0, moment = 0.0;
    for (size_t i = 0; i < cells.size(); ++i) {
      sum += cells[i][3];
      moment += cells[i][3] * ((double(i % n) + 0.5) / double(n) * 2.0 - 1.0);
    }
    return sum > 0.0 ? std::optional(moment / sum) : std::nullopt;
  };
  EXPECT_NEAR(across().value_or(9.0), 0.0, 0.01);

  PhNode3d *const box = showBox({0.4f, 0.4f, 0.4f}, {0.5f, 0.0f, 0.0f});
  emitter->setSource(PhRef<PhNode3d>(box));
  EXPECT_NEAR(across().value_or(9.0), 0.5, 0.02);
  box->setActive(false);
  EXPECT_FALSE(across());
  EXPECT_NE(field->status().message.find("Field Emitter"), std::string::npos);

  PhPointCloud cloud;
  const PhPointCloud::PackedPoint two[] = {{PhVector3f(0.0f, 0.1f, 0.0f)},
                                           {PhVector3f(0.0f, -0.1f, 0.0f)}};
  cloud.setPackedPoints(
      PhByteArray(reinterpret_cast<const uint8_t *>(two), sizeof(two)), 2);
  auto points = std::make_shared<PhPointCloudResource>();
  points->setPointCloud(std::move(cloud));
  auto drawn = std::make_shared<PhPointCloudRendererComponent3d>();
  drawn->setPointCloud(PhRef<PhPointCloudResource>(points));
  PhNode3d *const dots = add("Dots");
  dots->addComponent(drawn);
  dots->transform().setPosition({-0.4f, 0.0f, 0.0f});
  emitter->setSource(PhRef<PhNode3d>(dots));
  EXPECT_NEAR(across().value_or(9.0), -0.4, 0.02);

  // Particles go their own way in the world, whatever their node does then.
  auto asset = std::make_shared<PhParticleResource>();
  PhParticleSettings flying = *asset->settings();
  flying.shape = PhParticleShape::Point;
  flying.rate = 200.0f;
  flying.lifetime = {5.0f, 5.0f};
  flying.speed = {0.0f, 0.0f};
  flying.gravity = {0.0f, 0.0f, 0.0f};
  asset->setSettings(flying);
  auto sparks = std::make_shared<PhParticleComponent3d>();
  sparks->setParticles(PhRef<PhParticleResource>(asset));
  PhNode3d *const from = add("Sparks");
  from->addComponent(sparks);
  from->transform().setPosition({0.7f, 0.0f, 0.0f});
  emitter->setSource(PhRef<PhNode3d>(from));
  EXPECT_FALSE(across()) << "there are none yet";
  sparks->play();
  run(0.5);
  EXPECT_NEAR(across().value_or(9.0), 0.7, 0.02);
}

TEST(PhVolumeMaterial, IsSavedAndReadBack) {
  PhVolumeMaterialResource material;
  const auto before = material.look();
  PhVolumeLook look;
  look.opacity = 2.5f;
  look.scattering = 0.75f;
  look.flame = 12.0f;
  look.flameColors = PhGradient({{0.5f, PhColor(0.0f, 0.5f, 1.0f, 0.25f)}});
  look.flameHeat = PhVector2f(0.5f, 3.0f);
  look.detail = 0.5f;
  look.detailSize = 0.07f;
  look.detailSpeed = -1.0f;
  material.setLook(look);
  EXPECT_NE(material.look(), before);
  EXPECT_EQ(*before, PhVolumeLook()) << "whoever took it has what it was";
  PhVolumeMaterialResource again;
  PhReflectionArchive::load(
      &again, again.typeInfo(),
      PhReflectionArchive::save(&material, material.typeInfo()));
  EXPECT_EQ(*again.look(), look);
  look.detail = 7.0f;
  material.setLook(look);
  EXPECT_EQ(material.look()->detail, 1.0f);
}

// ⚠️ Last: the clock cannot be let go of again (PhShowClock). A movie render at
// ten pictures a second has all the steps between, as one at thirty does.
TEST_F(PhVolumeField, LeavesNothingOutOfAMovie) {
  field->play();
  run(1.2);
  field->pause();
  const auto live = smokeOf(*field);
  PhShowClock::drive(0);
  field->stop();
  scene.advanceContent(now);
  field->play();
  for (int i = 0; i < 6; ++i)
    scene.advanceContent(now += 0.2);
  EXPECT_NEAR(field->position(), 1.2, 1e-6);
  EXPECT_TRUE(same(live, smokeOf(*field)));
  EXPECT_EQ(field->status().severity, PhSeverity::Ok);
}
