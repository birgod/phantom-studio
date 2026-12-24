#include <PhEngine.hpp>
#include <asset/PhAsset.hpp>
#include <asset/preview/PhLottiePreviewProvider.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <resource/texture/PhTextureResource.hpp>
#include <resource/vector/PhLottieResource.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhLottieLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

#include <gtest/gtest.h>

// A Lottie animation in a layer, by the pixels of the canvas it is on.
namespace {

namespace fs = std::filesystem;
constexpr int kSize = 200;

// Of 40 x 40 and one second. A red bar as wide as the picture and 10 high goes
// from its top to its bottom; `opacity` in percent.
std::string barFile(const std::string &opacity = "100") {
  return R"({"v":"5.7.0","fr":30,"ip":0,"op":30,"w":40,"h":40,"layers":[)"
         R"({"ty":4,"nm":"a","ip":0,"op":30,"st":0,"sr":1,"ks":{"o":{"a":0,)"
         R"("k":)" +
         opacity +
         R"(},"p":{"a":1,"k":[{"t":0,"s":[20,5],"e":[20,35],)"
         R"("i":{"x":1,"y":1},"o":{"x":0,"y":0}},{"t":30}]}},"shapes":[)"
         R"({"ty":"rc","d":1,"s":{"a":0,"k":[40,10]},"p":{"a":0,"k":[0,0]},)"
         R"("r":{"a":0,"k":0}},{"ty":"fl","c":{"a":0,"k":[1,0,0]},)"
         R"("o":{"a":0,"k":100}}]}]})";
}

class PhLottieLayerRender : public ::testing::Test {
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
    file = fs::temp_directory_path() /
           (std::string("PhLottieLayerRender_") +
            ::testing::UnitTest::GetInstance()->current_test_info()->name() +
            ".json");
    canvasLayer =
        scene.rootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
    canvasLayer->setSize(
        {static_cast<float>(kSize), static_cast<float>(kSize)});
    auto component = std::make_shared<PhCanvasLayerComponent>();
    component->setBackgroundColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    canvas = component.get();
    canvasLayer->addComponent(std::move(component));
  }
  void TearDown() override {
    std::error_code ignored;
    fs::remove(file, ignored);
  }

  std::shared_ptr<PhLottieResource> read(const std::string &json) {
    std::ofstream(file) << json;
    auto animation = std::make_shared<PhLottieResource>();
    animation->loadSource(file.string());
    animation->load();
    EXPECT_TRUE(animation->file()) << animation->status().message;
    return animation;
  }
  void show(const std::string &json) {
    layer = canvasLayer->addChild(std::make_unique<PhLayer>("Lottie"));
    auto component = std::make_shared<PhLottieLayerComponent>();
    lottie = component.get();
    lottie->setAnimation(PhRef<PhLottieResource>(read(json)));
    layer->addComponent(std::move(component));
    layer->addComponent(std::make_shared<PhRendererLayerComponent>());
  }
  void draw(double seconds = 0.0) {
    scene.load(); // once: its content is brought up to date from then on
    scene.advanceContent(now += seconds);
    scene.beginRenderEpoch();
    int w = 0, h = 0;
    auto texture = canvas->renderToTexture(w, h);
    ASSERT_TRUE(texture && w > 0 && h > 0);
    auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
    auto cb = gs->device()->acquireCommandBuffer();
    ASSERT_TRUE(cb && cb->isValid());
    image.resize(w, h, PhImage::Format::RGBA8);
    ASSERT_TRUE(texture->download(*cb, image.data()));
  }
  float redAt(int x, int y) const { return image.getPixel(x, y).r; }
  // The middle of the bar on the canvas, from its top.
  float barAt() const {
    float sum = 0.0f, moment = 0.0f;
    for (int y = 0; y < kSize; ++y) {
      sum += redAt(kSize / 2, y);
      moment += redAt(kSize / 2, y) * (static_cast<float>(y) + 0.5f);
    }
    return sum > 0.0f ? moment / sum : -1.0f;
  }

  fs::path file;
  PhSceneComposite scene;
  double now = 0.0;
  PhLayer *canvasLayer = nullptr, *layer = nullptr;
  PhCanvasLayerComponent *canvas = nullptr;
  PhLottieLayerComponent *lottie = nullptr;
  PhImage image;
};

bool PhLottieLayerRender::_engineReady = false;

} // namespace

TEST_F(PhLottieLayerRender, IsAsLargeAsItsFileSaysUntilSomebodyElseDoes) {
  show(barFile());
  draw();
  draw();
  EXPECT_NEAR(layer->size().x(), 40.0f, 1e-3f);
  EXPECT_NEAR(layer->size().y(), 40.0f, 1e-3f);
  layer->setScale({3.0f, 3.0f});
  draw();
  EXPECT_NEAR(layer->size().x(), 40.0f, 1e-3f);
  layer->setSize({120.0f, 60.0f});
  draw();
  EXPECT_NEAR(layer->size().x(), 120.0f, 1e-3f);
}

// While the scene is stopped its own buttons play it, and it stands still
// without them.
TEST_F(PhLottieLayerRender, IsPlayedAndHeld) {
  show(barFile());
  layer->setSize({kSize, kSize});
  draw();
  EXPECT_NEAR(barAt(), 25.0f, 0.5f);
  EXPECT_FALSE(scene.hasLiveContent());
  draw(0.25);
  EXPECT_NEAR(barAt(), 25.0f, 0.5f);
  lottie->play();
  EXPECT_TRUE(scene.hasLiveContent());
  draw(0.5);
  EXPECT_NEAR(barAt(), 100.0f, 0.5f);
  // Between two of its frames too.
  draw(0.25 + 1.0 / 60.0);
  EXPECT_NEAR(barAt(), 25.0f + 150.0f * (0.75f + 1.0f / 60.0f), 0.5f);
  draw(0.5);
  EXPECT_NEAR(barAt(), 25.0f + 150.0f * (0.25f + 1.0f / 60.0f), 0.5f);
  lottie->pause();
  draw(0.5);
  EXPECT_NEAR(barAt(), 25.0f + 150.0f * (0.25f + 1.0f / 60.0f), 0.5f);
  lottie->seek(0.5);
  draw();
  EXPECT_NEAR(barAt(), 100.0f, 0.5f);
  lottie->stop();
  draw();
  EXPECT_NEAR(barAt(), 25.0f, 0.5f);
}

TEST_F(PhLottieLayerRender, ASceneThatPlaysPlaysIt) {
  show(barFile());
  layer->setSize({kSize, kSize});
  scene.load();
  scene.start();
  scene.update(0.5);
  draw(0.5);
  // Once, and not for the scene's time and its content's.
  EXPECT_NEAR(barAt(), 100.0f, 0.5f);
  scene.stop();
  draw();
  EXPECT_NEAR(barAt(), 25.0f, 0.5f);
}

TEST_F(PhLottieLayerRender, FadesOverWhatIsUnderIt) {
  show(barFile("50"));
  layer->setSize({kSize, kSize});
  draw();
  EXPECT_NEAR(redAt(100, 25), 0.5f, 0.02f);
  layer->setOpacity(0.5f);
  draw();
  EXPECT_NEAR(redAt(100, 25), 0.25f, 0.02f);
}

// The edge of what is scaled is as sharp as at its own size.
TEST_F(PhLottieLayerRender, StaysSharpWhenScaled) {
  show(barFile());
  layer->setSize({40.0f, 40.0f});
  layer->setScale({5.0f, 5.0f});
  lottie->seek(0.5);
  draw();
  EXPECT_NEAR(barAt(), 100.0f, 0.5f);
  int between = 0;
  for (int y = 0; y < kSize; ++y)
    between += redAt(kSize / 2, y) >= 0.05f && redAt(kSize / 2, y) <= 0.95f;
  EXPECT_LE(between, 4);
  const PhGpuTexture *texture = lottie->providedTexture()->gpuTexture();
  ASSERT_NE(texture, nullptr);
  EXPECT_GE(texture->width(), 200u);
  EXPECT_LE(texture->width(), 240u);
  // A little larger, it is the same texture.
  layer->setScale({5.2f, 5.2f});
  draw();
  EXPECT_EQ(lottie->providedTexture()->gpuTexture(), texture);
}

TEST_F(PhLottieLayerRender, AnotherFileTakesItsPlace) {
  show(barFile());
  layer->setSize({kSize, kSize});
  lottie->seek(0.5);
  draw();
  EXPECT_NEAR(redAt(100, 100), 1.0f, 0.02f);
  lottie->setAnimation(PhRef<PhLottieResource>(read(barFile("50"))));
  draw();
  EXPECT_NEAR(redAt(100, 100), 0.5f, 0.02f);
  lottie->setAnimation({});
  draw();
  EXPECT_NEAR(redAt(100, 100), 0.0f, 0.02f);
}

TEST_F(PhLottieLayerRender, HasAThumbnailWithStraightColours) {
  std::ofstream(file) << barFile("50");
  PhLottiePreviewProvider provider;
  const auto thumbnail = provider.generate(PhAsset(), file.string(), 80);
  ASSERT_NE(thumbnail, nullptr);
  EXPECT_EQ(thumbnail->width(), 80);
  EXPECT_EQ(thumbnail->height(), 80);
  const PhColor bar = thumbnail->getPixel(40, 40);
  EXPECT_NEAR(bar.r, 1.0f, 0.02f);
  EXPECT_NEAR(bar.a, 0.5f, 0.02f);
  EXPECT_NEAR(thumbnail->getPixel(40, 5).a, 0.0f, 0.02f);
}
