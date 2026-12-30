#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhVisibleRangeComponent3d.hpp>

#include <memory>
#include <vector>

#include <gtest/gtest.h>

// Seen from above at two heights: a node that shows at some distances only.
namespace {

constexpr int kSize = 128;
constexpr PhColor kBlack(0.0f, 0.0f, 0.0f, 1.0f);
constexpr PhColor kRed(1.0f, 0.0f, 0.0f, 1.0f);
constexpr PhColor kGreen(0.0f, 1.0f, 0.0f, 1.0f);

class PhVisibleRangeRender : public ::testing::Test {
protected:
  static bool _engineReady;
  std::vector<std::shared_ptr<void>> kept;
  PhScene3d scene;
  PhScene3dRenderer renderer;
  PhCameraComponent3d *low = nullptr;  // 5 m up
  PhCameraComponent3d *high = nullptr; // 20 m up, with a narrower view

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
    renderer.setSize(kSize, kSize);
    if (!renderer.isReady())
      GTEST_SKIP() << "offscreen render unavailable";
    renderer.postProcess().setToneMapping(PhToneMapping::None);
    renderer.postProcess().setFxaaEnabled(false);
    renderer.setClearColor(kBlack);
    scene.setAmbientLight(kBlack);
    low = camera(5.0f, 60.0f);
    high = camera(20.0f, 16.0f);
  }

  PhNode3d *add(const PhVector3f &at) {
    auto *node = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Node"));
    node->transform().setPosition(at);
    return node;
  }
  template <typename T> static T &give(PhNode3d *node) {
    auto component = std::make_shared<T>();
    T &raw = *component;
    node->addComponent(std::move(component));
    return raw;
  }
  PhCameraComponent3d *camera(float height, float angle) {
    auto *eye = add({0.0f, height, 0.0f});
    eye->setEulerAngles({90.0f, 0.0f, 0.0f});
    auto &made = give<PhCameraComponent3d>(eye);
    made.setResolution({kSize, kSize});
    made.setPerspective(angle, 0.1f, 100.0f);
    made.setAntiAliasing(PhCameraComponent3d::AntiAliasing::None);
    return &made;
  }
  PhNode3d *plate(const PhVector3f &at, float size,
                  std::shared_ptr<PhMaterial3dResource> material) {
    auto mesh = std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makePlaneGeometry(size, size));
    kept.push_back(mesh);
    kept.push_back(material);
    auto *node = add(at);
    give<PhMeshComponent3d>(node).setMesh(PhRef<PhMesh3dResource>(mesh));
    give<PhMeshRendererComponent3d>(node).setMaterialAt(0, material);
    return node;
  }
  static std::shared_ptr<PhMaterial3dResource> paint(const PhColor &color) {
    auto material = std::make_shared<PhUnlitMaterial3dResource>();
    material->setBaseColor(color);
    return material;
  }
  static void range(PhNode3d *node, float from, float to) {
    auto &made = give<PhVisibleRangeComponent3d>(node);
    made.setFrom(from);
    made.setTo(to);
  }

  PhColor lookAt(PhCameraComponent3d *by, int x, int y) {
    scene.load();
    scene.setRuntimeCamera(by);
    EXPECT_TRUE(renderer.render(scene));
    const PhImage *image = renderer.image();
    EXPECT_NE(image, nullptr);
    return image ? image->getPixel(x, y) : PhColor();
  }
};

bool PhVisibleRangeRender::_engineReady = false;

#define EXPECT_LOOKS(is, color)                                                \
  do {                                                                         \
    const PhColor was = is;                                                    \
    EXPECT_NEAR(was.r, (color).r, 0.02f);                                      \
    EXPECT_NEAR(was.g, (color).g, 0.02f);                                      \
    EXPECT_NEAR(was.b, (color).b, 0.02f);                                      \
  } while (false)

} // namespace

TEST_F(PhVisibleRangeRender, EachCameraGoesByItsOwnDistance) {
  range(plate({0.0f, 0.0f, 0.0f}, 3.0f, paint(kRed)), 0.0f, 10.0f);
  range(plate({0.0f, 0.0f, 0.0f}, 3.0f, paint(kGreen)), 10.0f, 30.0f);
  for (int i = 0; i < 2; ++i) {
    EXPECT_LOOKS(lookAt(low, kSize / 2, kSize / 2), kRed);
    EXPECT_LOOKS(lookAt(high, kSize / 2, kSize / 2), kGreen);
  }
  high->node()->transform().setPosition({0.0f, 30.0f, 0.0f});
  EXPECT_LOOKS(lookAt(high, kSize / 2, kSize / 2), kBlack);
}

// The shadow lies beside the plate, where both cameras see it.
TEST_F(PhVisibleRangeRender, ItsShadowGoesOnceNobodySeesIt) {
  auto chalk = std::make_shared<PhPbrMaterial3dResource>();
  chalk->setSpecularRoughness(1.0f);
  chalk->setSpecularWeight(0.0f);
  plate({0.0f, 0.0f, 0.0f}, 20.0f, chalk);
  range(plate({-1.0f, 1.0f, 0.0f}, 1.0f, paint(kRed)), 0.0f, 10.0f);
  auto *lamp = add({-5.0f, 5.0f, 0.0f});
  lamp->transform().lookAt(PhVector3f::Zero());
  auto &sun = give<PhLightComponent3d>(lamp);
  sun.setLightType(PhLightComponent3d::LightType::Directional);
  sun.setIntensity(3.0f);
  sun.setCastShadows(true);

  const auto shade = [&](PhCameraComponent3d *by) {
    return lookAt(by, kSize / 2, kSize / 2).r;
  };
  EXPECT_LT(shade(low), 0.1f);
  EXPECT_LT(shade(low), 0.1f);
  EXPECT_LT(shade(high), 0.1f) << "it is there for the other one";
  // Which then looks no more.
  float after = 0.0f;
  int rounds = 0;
  while (after < 0.1f && rounds < 200) {
    after = shade(high);
    ++rounds;
  }
  EXPECT_GT(after, 0.3f);
  EXPECT_GT(rounds, 100);
  EXPECT_LT(rounds, 140);
  shade(low);
  EXPECT_LT(shade(low), 0.1f) << "from the next picture on";
}
