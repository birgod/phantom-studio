#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhLitMaterial3dResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

#include <gtest/gtest.h>

// A scene of hundreds of lamps: each shines where it is, and what is drawn is
// the same as if every one were looked at everywhere.
namespace {

constexpr int kSize = 256;
constexpr int kAcross = 16; // lamps, both ways
const PhColor kBlack(0.0f, 0.0f, 0.0f, 1.0f);

class PhManyLightsRender : public ::testing::Test {
protected:
  static bool _engineReady;

  PhScene3d scene;
  std::vector<std::shared_ptr<void>> kept;
  PhScene3dRenderer renderer;
  PhCameraComponent3d *camera = nullptr;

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
    scene.setAmbientLight(kBlack);
    scene.setClearColor(kBlack);
    // A metre of the floor is a sixteenth of the picture: right is +x, up +z.
    auto *eye = add({0.0f, 20.0f, 0.0f});
    eye->setEulerAngles({90.0f, 0.0f, 0.0f});
    camera = &give<PhCameraComponent3d>(eye);
    camera->setResolution({kSize, kSize});
    camera->setOrthographic(-8.0f, 8.0f, -8.0f, 8.0f, 0.1f, 100.0f);
    camera->setAntiAliasing(PhCameraComponent3d::AntiAliasing::None);
    scene.setRuntimeCamera(camera);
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

  PhNode3d *show(std::shared_ptr<PhMesh3d> shape,
                 std::shared_ptr<PhMaterial3dResource> material) {
    auto mesh = std::make_shared<PhMesh3dResource>(std::move(shape));
    kept.push_back(mesh);
    kept.push_back(material);
    auto *node = add({});
    give<PhMeshComponent3d>(node).setMesh(PhRef<PhMesh3dResource>(mesh));
    give<PhMeshRendererComponent3d>(node).setMaterialAt(0, material);
    return node;
  }

  static std::shared_ptr<PhPbrMaterial3dResource> chalk() {
    auto material = std::make_shared<PhPbrMaterial3dResource>();
    material->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    material->setSpecularWeight(0.0f);
    material->setSpecularRoughness(1.0f);
    return material;
  }

  static float middleOf(int i) { return float(i) - kAcross / 2 + 0.5f; }
  static PhColor colorOf(int x, int y) {
    return PhColor(x % 2 ? 1.0f : 0.2f, y % 2 ? 1.0f : 0.2f,
                   (x + y) % 3 ? 0.2f : 1.0f, 1.0f);
  }

  // One over each square metre, that reaches no further than its own.
  std::vector<PhLightComponent3d *> hang(float range = 0.5f) {
    std::vector<PhLightComponent3d *> lamps;
    for (int y = 0; y < kAcross; ++y)
      for (int x = 0; x < kAcross; ++x) {
        auto &lamp =
            give<PhLightComponent3d>(add({middleOf(x), 0.3f, middleOf(y)}));
        lamp.setLightType(PhLightComponent3d::LightType::Point);
        lamp.setColor(colorOf(x, y));
        lamp.setIntensity(1.0f);
        lamp.setRange(range);
        lamp.setCastShadows(false);
        lamps.push_back(&lamp);
      }
    return lamps;
  }

  PhImage draw() {
    scene.load();
    scene.advanceContent(0.0);
    renderer.setClearColor(scene.clearColor());
    EXPECT_TRUE(renderer.render(scene));
    const PhImage *image = renderer.image();
    PhImage copy(kSize, kSize, PhPixelFormat::RGBA8);
    EXPECT_NE(image, nullptr);
    if (image)
      std::memcpy(copy.data(), image->data(), size_t(kSize) * kSize * 4);
    return copy;
  }

  static PhColor under(const PhImage &image, int x, int y) {
    constexpr int kStep = kSize / kAcross;
    return image.getPixel(x * kStep + kStep / 2,
                          kSize - 1 - (y * kStep + kStep / 2));
  }
};

bool PhManyLightsRender::_engineReady = false;

TEST_F(PhManyLightsRender, EachOfThemShinesWhereItIs) {
  for (const bool lit : {false, true}) {
    std::shared_ptr<PhMaterial3dResource> material = chalk();
    if (lit) {
      auto plain = std::make_shared<PhLitMaterial3dResource>();
      plain->setSpecular(0.0f);
      material = plain;
    }
    auto *floor =
        show(PhPrimitiveMesh3d::makePlaneGeometry(16.0f, 16.0f), material);
    std::vector<PhNode3d *> nodes;
    for (auto *lamp : hang())
      nodes.push_back(lamp->node());
    const PhImage image = draw();
    for (int y = 0; y < kAcross; ++y)
      for (int x = 0; x < kAcross; ++x) {
        const PhColor is = under(image, x, y);
        const PhColor color = colorOf(x, y);
        ASSERT_GT(std::max({is.r, is.g, is.b}), 0.1f) << x << ", " << y;
        // The same share of each colour.
        const float much = std::max({is.r, is.g, is.b});
        const float most = std::max({color.r, color.g, color.b});
        const auto near = [&](float a, float b) {
          return std::abs(std::pow(a / much, 2.2f) - b / most) < 0.06f;
        };
        EXPECT_TRUE(near(is.r, color.r) && near(is.g, color.g) &&
                    near(is.b, color.b))
            << x << ", " << y << ": " << is.r << " " << is.g << " " << is.b;
      }
    floor->setActive(false);
    for (auto *node : nodes)
      node->setActive(false);
  }
}

// The last of two hundred and fifty-six is one like the first, and there are no
// more.
TEST_F(PhManyLightsRender, TheFirstOfThemAreTaken) {
  show(PhPrimitiveMesh3d::makePlaneGeometry(16.0f, 16.0f), chalk());
  const auto lamps = hang();
  ASSERT_EQ(lamps.size(), 256u);
  // Over the last square, but one too many.
  auto &more = give<PhLightComponent3d>(
      add({middleOf(kAcross - 1), 0.3f, middleOf(kAcross - 1)}));
  more.setLightType(PhLightComponent3d::LightType::Point);
  more.setIntensity(3.0f);
  more.setRange(0.5f);
  more.setCastShadows(false);
  // Too weak to see; one of no strength at all would not be counted.
  lamps.back()->setIntensity(1e-5f);
  const PhColor last = under(draw(), kAcross - 1, kAcross - 1);
  EXPECT_LT(std::max({last.r, last.g, last.b}), 0.02f);
  lamps.front()->setEnabled(false);
  EXPECT_GT(under(draw(), kAcross - 1, kAcross - 1).r, 0.1f);
}

// Through a lens, with lamps that reach over one another, before and behind the
// eye: every pixel is what it is when nothing is left out. Each lamp shining on
// one thing alone, or on all of them, goes round the grid or not.
TEST_F(PhManyLightsRender, NoneIsMissedAnywhereInTheView) {
  camera->setPerspective(70.0f, 0.05f, 100.0f);
  camera->node()->transform().setPosition({0.0f, 1.0f, -6.0f});
  camera->node()->transform().lookAt(PhVector3f(0.5f, 0.4f, 0.0f));
  show(PhPrimitiveMesh3d::makePlaneGeometry(40.0f, 40.0f), chalk());
  show(PhPrimitiveMesh3d::makeSphereGeometry(1.0f, 48, 32), chalk())
      ->transform()
      .setPosition({0.5f, 1.0f, 0.5f});
  const auto lamps = hang(2.5f);
  for (size_t i = 0; i < lamps.size(); ++i) {
    lamps[i]->setIntensity(0.06f);
    if (i % 5 == 0) {
      lamps[i]->setLightType(PhLightComponent3d::LightType::Spot);
      lamps[i]->setSpotAngle(40.0f);
      lamps[i]->node()->setEulerAngles({60.0f, float(i * 37 % 360), 0.0f});
      lamps[i]->setIntensity(1.0f);
    } else if (i % 5 == 1) {
      lamps[i]->setLightType(PhLightComponent3d::LightType::Rectangle);
      lamps[i]->node()->setEulerAngles({90.0f, 0.0f, 0.0f});
    }
  }
  const PhImage all = draw();
  // A few lamps at a time, which add up to the same light.
  std::vector<float> sum(size_t(kSize) * kSize * 3, 0.0f);
  constexpr int kParts = 8;
  const auto lightOf = [](float signal) { return std::pow(signal, 2.2f); };
  for (int part = 0; part < kParts; ++part) {
    for (size_t i = 0; i < lamps.size(); ++i)
      lamps[i]->setEnabled(int(i % kParts) == part);
    const PhImage some = draw();
    for (int y = 0; y < kSize; ++y)
      for (int x = 0; x < kSize; ++x) {
        const PhColor c = some.getPixel(x, y);
        float *const to = &sum[(size_t(y) * kSize + x) * 3];
        to[0] += lightOf(c.r);
        to[1] += lightOf(c.g);
        to[2] += lightOf(c.b);
      }
  }
  int lit = 0, wrong = 0;
  for (int y = 0; y < kSize; ++y)
    for (int x = 0; x < kSize; ++x) {
      const PhColor c = all.getPixel(x, y);
      const float *const s = &sum[(size_t(y) * kSize + x) * 3];
      const float is[] = {c.r, c.g, c.b};
      for (int k = 0; k < 3; ++k) {
        if (is[k] > 0.99f)
          continue;
        lit += is[k] > 0.1f;
        // Eight pictures, each rounded to a step.
        wrong += std::abs(is[k] - std::pow(s[k], 1.0f / 2.2f)) > 0.03f;
      }
    }
  EXPECT_GT(lit, 20000);
  EXPECT_LT(wrong, lit / 200);
}

// More than there is room for in the maps: those first in the scene have
// theirs, and the others shine all the same.
TEST_F(PhManyLightsRender, ShadowsGoToTheFirstThatCast) {
  show(PhPrimitiveMesh3d::makePlaneGeometry(16.0f, 16.0f), chalk());
  // Between the two rows as many below the floor as fill up the room.
  constexpr int kRoom = (PhShadowAtlas::LargestSize / PhShadowAtlas::MapSize) *
                        (PhShadowAtlas::LargestSize / PhShadowAtlas::MapSize);
  for (int y = 0; y < 3; ++y)
    for (int x = 0; x < (y == 1 ? kRoom - kAcross : kAcross); ++x) {
      auto *node = add(y == 1 ? PhVector3f(0.0f, -3.0f, 0.0f)
                              : PhVector3f(middleOf(x), 3.0f, middleOf(y / 2)));
      node->setEulerAngles({90.0f, 0.0f, 0.0f});
      auto &lamp = give<PhLightComponent3d>(node);
      lamp.setLightType(PhLightComponent3d::LightType::Spot);
      lamp.setSpotAngle(14.0f);
      lamp.setIntensity(30.0f);
      lamp.setRange(6.0f);
      lamp.setCastShadows(true);
    }
  auto *roof = show(PhPrimitiveMesh3d::makePlaneGeometry(16.0f, 2.0f), chalk());
  roof->transform().setPosition({0.0f, 1.0f, middleOf(0) + 0.5f});
  // It stands in the light, and not in the view.
  roof->setLayer(2);
  camera->setCullingMask(1);
  const PhImage image = draw();
  int dark = 0, bright = 0;
  for (int x = 0; x < kAcross; ++x) {
    dark += under(image, x, 0).r < 0.05f;
    bright += under(image, x, 1).r > 0.2f;
  }
  EXPECT_EQ(dark, kAcross);
  EXPECT_EQ(bright, kAcross);
}

} // namespace
