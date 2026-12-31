#include <PhEngine.hpp>
#include <asset/PhAsset.hpp>
#include <asset/preview/PhLottiePreviewProvider.hpp>
#include <codec/PhCodecs.hpp>
#include <core/PhBase64.hpp>
#include <core/PhColor.hpp>
#include <core/PhGradient.hpp>
#include <core/PhImage.hpp>
#include <core/PhImageOps.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <resource/texture/PhTextureResource.hpp>
#include <resource/vector/PhLottieResource.hpp>
#include <scene/PhControlBoard.hpp>
#include <scene/PhPointerRouting.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhLottieLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <serialization/PhReflectionArchive.hpp>
#include "PhCanvasPixels.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>
#include <miniz.h>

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

// Of 100 x 100, two seconds, nothing in it moves of itself. All of it is
// filled in "fill", red; over its left half goes "cover", which an expression
// makes blue. The word "word" is white, and there is none.
const std::string kOpen =
    R"({"v":"5.9.0","fr":30,"ip":0,"op":60,"w":100,"h":100,)"
    R"("fonts":{"list":[{"fName":"F","fFamily":"Arial","fStyle":"Regular"}]},)"
    R"("markers":[{"tm":0,"cm":"first","dr":30},{"tm":30,"cm":"then",)"
    R"("dr":30}],"slots":{"fill":{"p":{"a":0,"k":[1,0,0]}}},"layers":[)"
    R"({"ty":5,"nm":"t","ip":0,"op":60,"st":0,"sr":1,"ks":{"p":{"a":0,)"
    R"("k":[50,95,0]}},"t":{"d":{"k":[{"s":{"s":120,"f":"F","t":"","j":2,)"
    R"("tr":0,"lh":120,"fc":[1,1,1]},"t":0}],"sid":"word"},"p":{},)"
    R"("m":{"g":1},"a":[]}},)"
    R"({"ty":4,"nm":"b","ip":0,"op":60,"st":0,"sr":1,"ks":{},"shapes":[)"
    R"({"ty":"gr","it":[{"ty":"rc","p":{"a":0,"k":[25,50]},"s":{"a":0,)"
    R"("k":[50,100]},"r":{"a":0,"k":0}},{"ty":"fl","c":{"a":0,"k":[0,1,0],)"
    R"("x":"var $bm_rt = [0, value[0], 1];","sid":"cover"},)"
    R"("o":{"a":0,"k":100}},{"ty":"tr"}]}]},)"
    R"({"ty":4,"nm":"a","ip":0,"op":60,"st":0,"sr":1,"ks":{},"shapes":[)"
    R"({"ty":"gr","it":[{"ty":"rc","p":{"a":0,"k":[50,50]},"s":{"a":0,)"
    R"("k":[100,100]},"r":{"a":0,"k":0}},{"ty":"fl","c":{"sid":"fill"},)"
    R"("o":{"a":0,"k":100}},{"ty":"tr"}]}]}]})";

PhVariant colour(double r, double g, double b) {
  const std::vector<double> numbers{r, g, b, 1.0};
  return PhVariant(
      std::make_shared<std::vector<PhVariant>>(numbers.begin(), numbers.end()));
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
    std::ofstream(file, std::ios::binary) << json;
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
    ASSERT_TRUE(phDownload8Bits(*cb, *texture, image.data()));
  }
  float redAt(int x, int y) const { return image.getPixel(x, y).r; }
  void expectColour(int x, int y, float r, float g, float b) const {
    const PhColor seen = image.getPixel(x, y);
    EXPECT_NEAR(seen.r, r, 0.02f) << x << ", " << y;
    EXPECT_NEAR(seen.g, g, 0.02f) << x << ", " << y;
    EXPECT_NEAR(seen.b, b, 0.02f) << x << ", " << y;
  }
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

TEST_F(PhLottieLayerRender, WhatItsFileLeavesOpenIsSet) {
  show(kOpen);
  layer->setSize({kSize, kSize});
  draw();
  expectColour(150, 10, 1.0f, 0.0f, 0.0f);
  expectColour(10, 10, 0.0f, 0.0f, 1.0f);
  // It holds still, and shows another value all the same.
  lottie->setValue("fill", colour(0.0, 1.0, 0.0));
  draw();
  expectColour(150, 10, 0.0f, 1.0f, 0.0f);
  expectColour(10, 10, 0.0f, 0.0f, 1.0f);
  // In place of an expression, which is back when the value is not.
  lottie->setValue("cover", colour(1.0, 1.0, 0.0));
  draw();
  expectColour(150, 10, 0.0f, 1.0f, 0.0f);
  expectColour(10, 10, 1.0f, 1.0f, 0.0f);
  lottie->setValue("cover", {});
  draw(1.0 / 30.0);
  expectColour(150, 10, 0.0f, 1.0f, 0.0f);
  expectColour(10, 10, 0.0f, 0.0f, 1.0f);
  lottie->setValues({});
  draw();
  expectColour(150, 10, 1.0f, 0.0f, 0.0f);

  // As a colour does that is keyed.
  lottie->play();
  for (int i = 0; i <= 10; ++i) {
    lottie->setValue("fill", colour(0.0, i / 10.0, 1.0));
    draw(1.0 / 60.0);
    expectColour(150, 10, 0.0f, static_cast<float>(i) / 10.0f, 1.0f);
  }
}

TEST_F(PhLottieLayerRender, ATextIsAnother) {
  show(kOpen);
  layer->setSize({kSize, kSize});
  const auto white = [&] {
    int count = 0;
    for (int y = 0; y < kSize; ++y)
      for (int x = 0; x < kSize; ++x)
        count += image.getPixel(x, y).r > 0.9f && image.getPixel(x, y).g > 0.9f;
    return count;
  };
  draw();
  EXPECT_EQ(white(), 0);
  lottie->setValue("word", PhVariant(std::string("I")));
  draw();
  const int one = white();
  EXPECT_GT(one, 500);
  lottie->setValue("word", PhVariant(std::string("H")));
  draw();
  EXPECT_GT(white(), one * 3 / 2);
  lottie->setValue("word", {});
  draw();
  EXPECT_EQ(white(), 0);
}

// Another file of the same names is given the same values, one without them
// nothing, and they are not forgotten.
TEST_F(PhLottieLayerRender, ItsValuesStayWithTheLayer) {
  show(kOpen);
  layer->setSize({kSize, kSize});
  const auto count = [&] {
    return lottie->parameters().getAs<std::vector<PhVariant>>()->size();
  };
  lottie->setValue("fill", colour(0.0, 1.0, 0.0));
  EXPECT_EQ(count(), 3u);
  EXPECT_EQ(lottie->markerOptions(), "\tAll\nfirst\nthen");
  draw();
  lottie->setAnimation(PhRef<PhLottieResource>(read(barFile())));
  EXPECT_EQ(count(), 0u);
  draw();
  EXPECT_NEAR(barAt(), 25.0f, 0.5f);
  lottie->setAnimation(PhRef<PhLottieResource>(read(kOpen)));
  draw();
  expectColour(150, 10, 0.0f, 1.0f, 0.0f);
}

TEST_F(PhLottieLayerRender, PlaysOnePartOfIt) {
  show(kOpen);
  lottie->setMarker("then");
  draw();
  EXPECT_DOUBLE_EQ(lottie->duration(), 1.0);
  EXPECT_DOUBLE_EQ(lottie->transport()->duration(), 1.0);
  lottie->play();
  draw(1.25);
  EXPECT_NEAR(lottie->position(), 0.25, 1e-9);
  lottie->setLoop(false);
  draw(2.0);
  EXPECT_NEAR(lottie->position(), 1.0, 1e-9);
  EXPECT_FALSE(lottie->isPlaying());
  // The one that is over plays the next one.
  lottie->setMarker("first");
  EXPECT_TRUE(lottie->isPlaying());
  EXPECT_DOUBLE_EQ(lottie->position(), 0.0);
  draw(0.5);
  lottie->playMarker("first");
  EXPECT_DOUBLE_EQ(lottie->position(), 0.0);
  EXPECT_TRUE(lottie->isPlaying());
  lottie->setMarker("not there");
  EXPECT_DOUBLE_EQ(lottie->duration(), 2.0);
}

namespace {

std::string
zipOf(const std::vector<std::pair<std::string, std::string>> &files) {
  mz_zip_archive zip{};
  mz_zip_writer_init_heap(&zip, 0, 0);
  for (const auto &[name, bytes] : files)
    mz_zip_writer_add_mem(&zip, name.c_str(), bytes.data(), bytes.size(),
                          MZ_BEST_COMPRESSION);
  void *made = nullptr;
  size_t size = 0;
  mz_zip_writer_finalize_heap_archive(&zip, &made, &size);
  std::string out(static_cast<const char *>(made), size);
  mz_free(made);
  mz_zip_writer_end(&zip);
  return out;
}
std::string picture(const PhColor &color) {
  PhByteArray png;
  EXPECT_TRUE(PhEncodeImage(*PhImage::createSolid(8, 8, color), "png", png));
  return {reinterpret_cast<const char *>(png.data()), png.size()};
}

} // namespace

TEST_F(PhLottieLayerRender, AThemeGivesItOtherColours) {
  show(zipOf(
      {{"manifest.json", R"({"version":"2","animations":[{"id":"a"}],)"
                         R"("themes":[{"id":"green"},{"id":"moving"}]})"},
       {"a/a.json", kOpen},
       {"t/green.json",
        R"({"rules":[{"id":"fill","type":"Color","value":[0,1,0]},)"
        R"({"id":"cover","type":"Color","value":[1,1,0]}]})"},
       {"t/moving.json",
        R"({"rules":[{"id":"fill","type":"Color","keyframes":[)"
        R"({"frame":0,"value":[0,0,0]},{"frame":60,"value":[1,1,1]}]}]})"}}));
  layer->setSize({kSize, kSize});
  draw();
  expectColour(150, 10, 1.0f, 0.0f, 0.0f);
  lottie->setTheme("green");
  draw();
  expectColour(150, 10, 0.0f, 1.0f, 0.0f);
  expectColour(10, 10, 1.0f, 1.0f, 0.0f);
  // What is set of itself goes before it, and it is there again after that.
  lottie->setValue("fill", colour(0.0, 0.0, 1.0));
  draw();
  expectColour(150, 10, 0.0f, 0.0f, 1.0f);
  expectColour(10, 10, 1.0f, 1.0f, 0.0f);
  lottie->setValue("fill", {});
  draw();
  expectColour(150, 10, 0.0f, 1.0f, 0.0f);
  // Another one leaves nothing of it behind.
  lottie->setTheme("moving");
  lottie->seek(1.0);
  draw();
  expectColour(150, 10, 0.5f, 0.5f, 0.5f);
  expectColour(10, 10, 0.0f, 0.0f, 1.0f);
  lottie->setTheme("");
  draw();
  expectColour(150, 10, 1.0f, 0.0f, 0.0f);
}

// A gradient of another number of stops, and a picture of another size.
TEST_F(PhLottieLayerRender, AThemeHasGradientsAndPictures) {
  const std::string animation =
      R"({"v":"5.9.0","fr":30,"ip":0,"op":60,"w":100,"h":100,"assets":[)"
      R"({"id":"p","w":8,"h":8,"u":"i/","p":"red.png","e":0,"sid":"logo"}],)"
      R"("layers":[{"ty":2,"refId":"p","nm":"p","ip":0,"op":60,"st":0,"sr":1,)"
      R"("ks":{}},{"ty":4,"nm":"a","ip":0,"op":60,"st":0,"sr":1,"ks":{},)"
      R"("shapes":[{"ty":"gr","it":[{"ty":"rc","p":{"a":0,"k":[50,75]},)"
      R"("s":{"a":0,"k":[100,50]},"r":{"a":0,"k":0}},{"ty":"gf","t":1,)"
      R"("o":{"a":0,"k":100},"s":{"a":0,"k":[0,0]},"e":{"a":0,"k":[100,0]},)"
      R"("g":{"p":2,"k":{"a":0,"k":[0,1,0,0,1,1,0,0]},"sid":"sky"}},)"
      R"({"ty":"tr"}]}]}]})";
  show(
      zipOf({{"manifest.json", R"({"version":"2","animations":[{"id":"a"}],)"
                               R"("themes":[{"id":"t"}]})"},
             {"a/a.json", animation},
             {"i/red.png", picture(PhColor(1.0f, 0.0f, 0.0f, 1.0f))},
             {"i/blue.png", picture(PhColor(0.0f, 0.0f, 1.0f, 1.0f))},
             {"t/t.json",
              R"({"rules":[{"id":"sky","type":"Gradient","value":[)"
              R"({"offset":0,"color":[0,1,0]},{"offset":0.5,"color":[0,0,1]},)"
              R"({"offset":1,"color":[0,1,0,0]}]},{"id":"logo","type":"Image",)"
              R"("value":{"src":"blue.png","width":16,"height":16}}]})"}}));
  layer->setSize({kSize, kSize});
  draw();
  expectColour(8, 8, 1.0f, 0.0f, 0.0f);
  expectColour(24, 24, 0.0f, 0.0f, 0.0f);
  expectColour(100, 150, 1.0f, 0.0f, 0.0f);
  lottie->setTheme("t");
  draw();
  expectColour(8, 8, 0.0f, 0.0f, 1.0f);
  expectColour(24, 24, 0.0f, 0.0f, 1.0f);
  expectColour(1, 150, 0.0f, 1.0f, 0.0f);
  expectColour(100, 150, 0.0f, 0.0f, 1.0f);
  expectColour(198, 150, 0.0f, 0.0f, 0.0f);
  lottie->setTheme("");
  draw();
  expectColour(8, 8, 1.0f, 0.0f, 0.0f);
  expectColour(24, 24, 0.0f, 0.0f, 0.0f);
  expectColour(198, 150, 1.0f, 0.0f, 0.0f);
}

namespace {

// Of 100 x 100. A red picture, 40 x 40, at the top left; below it, from red to
// red, what is "sky". Beside the picture is another one that is not open,
// green, in the file itself.
std::string openPicture() {
  const auto data = [](const PhColor &color) {
    return "data:image/png;base64," + phBase64Encode(picture(color));
  };
  return R"({"v":"5.9.0","fr":30,"ip":0,"op":60,"w":100,"h":100,"assets":[)"
         R"({"id":"p","w":40,"h":40,"u":"","p":")" +
         data(PhColor(1.0f, 0.0f, 0.0f, 1.0f)) +
         R"(","e":1,"sid":"logo"},{"id":"q","w":40,"h":40,"u":"","p":")" +
         data(PhColor(0.0f, 1.0f, 0.0f, 1.0f)) +
         R"(","e":1}],"layers":[)"
         R"({"ty":2,"refId":"p","ip":0,"op":60,"st":0,"sr":1,"ks":{}},)"
         R"({"ty":2,"refId":"q","ip":0,"op":60,"st":0,"sr":1,)"
         R"("ks":{"p":{"a":0,"k":[50,0]}}},)"
         R"({"ty":4,"ip":0,"op":60,"st":0,"sr":1,"ks":{},"shapes":[)"
         R"({"ty":"gr","it":[{"ty":"rc","p":{"a":0,"k":[50,75]},"s":{"a":0,)"
         R"("k":[100,50]},"r":{"a":0,"k":0}},{"ty":"gf","t":1,"o":{"a":0,)"
         R"("k":100},"s":{"a":0,"k":[0,0]},"e":{"a":0,"k":[100,0]},"g":)"
         R"({"p":2,"k":{"a":0,"k":[0,1,0,0,1,1,0,0]},"sid":"sky"}},)"
         R"({"ty":"tr"}]}]}]})";
}

std::shared_ptr<PhImageTextureResource>
texture(const std::string &id, const PhColor &color, int w, int h) {
  auto made = PhEngine::instance()
                  .getSubsystem<PhResourceServer>()
                  .create<PhImageTextureResource>(id);
  made->setImage(PhImage::createSolid(w, h, color));
  return made;
}

} // namespace

TEST_F(PhLottieLayerRender, ItsPicturesAndGradientsAreSet) {
  show(openPicture());
  layer->setSize({kSize, kSize});
  draw();
  expectColour(40, 40, 1.0f, 0.0f, 0.0f);
  expectColour(120, 40, 0.0f, 1.0f, 0.0f);
  expectColour(100, 150, 1.0f, 0.0f, 0.0f);
  // Wider than high: all of it, in the middle of where the file's own is.
  const auto blue =
      texture("lottie-blue", PhColor(0.0f, 0.0f, 1.0f, 1.0f), 16, 8);
  lottie->setValue("logo", PhVariant(blue->id()));
  const PhGradient sky({{0.0f, PhColor(0.0f, 1.0f, 0.0f, 1.0f)},
                        {0.5f, PhColor(0.0f, 0.0f, 1.0f, 1.0f)},
                        {1.0f, PhColor(0.0f, 1.0f, 0.0f, 0.0f)}});
  lottie->setValue("sky", PhVariant(std::make_shared<PhGradient>(sky)));
  draw();
  expectColour(40, 40, 0.0f, 0.0f, 1.0f);
  expectColour(4, 24, 0.0f, 0.0f, 1.0f);
  expectColour(76, 56, 0.0f, 0.0f, 1.0f);
  expectColour(40, 12, 0.0f, 0.0f, 0.0f);
  expectColour(40, 68, 0.0f, 0.0f, 0.0f);
  expectColour(120, 40, 0.0f, 1.0f, 0.0f);
  expectColour(1, 150, 0.0f, 1.0f, 0.0f);
  expectColour(100, 150, 0.0f, 0.0f, 1.0f);
  expectColour(198, 150, 0.0f, 0.0f, 0.0f);
  EXPECT_FALSE(scene.hasLiveContent());
  EXPECT_TRUE(blue->isEnabled());

  lottie->setPictureFit("logo", "Fill");
  // A file has them as plain data.
  auto *type = PhTypeRegistry::getType<PhLottieLayerComponent>();
  const PhArchive saved =
      PhArchive::fromJson(PhReflectionArchive::save(lottie, type).toJson());
  PhLottieLayerComponent restored;
  ASSERT_TRUE(PhReflectionArchive::load(&restored, type, saved));
  const auto values =
      restored.values().getAs<std::map<std::string, PhVariant>>();
  ASSERT_TRUE(values && values->contains("sky") && values->contains("logo"));
  EXPECT_EQ(PhGradient::fromPlain(values->at("sky")), sky);
  EXPECT_EQ(values->at("logo").toString(), blue->id());
  const auto fits =
      restored.pictureFits().getAs<std::map<std::string, PhVariant>>();
  ASSERT_TRUE(fits && fits->contains("logo"));
  EXPECT_EQ(fits->at("logo").toString(), "Fill");

  // An id of nothing leaves the file's own, as none does.
  lottie->setValue("logo", PhVariant("lottie-nothing"));
  lottie->setValue("sky", {});
  draw();
  expectColour(40, 12, 1.0f, 0.0f, 0.0f);
  expectColour(100, 150, 1.0f, 0.0f, 0.0f);
  EXPECT_FALSE(blue->isEnabled());
  lottie->setValue("logo", PhVariant(blue->id()));
  draw();
  expectColour(40, 40, 0.0f, 0.0f, 1.0f);
  lottie->setValue("logo", {});
  draw();
  expectColour(40, 40, 1.0f, 0.0f, 0.0f);
}

// One picture, twice as wide as high, in two places as wide as high; one of
// them is used by two layers.
TEST_F(PhLottieLayerRender, APictureIsPutInOneOfThreeWays) {
  using Names = std::vector<std::string>;
  const auto place = [](const char *id, const char *name) {
    return std::string(R"({"id":")") + id +
           R"(","w":40,"h":40,"u":"","p":"no.png","e":0,"sid":")" + name +
           R"("})";
  };
  const auto layerAt = [](const char *id, const char *at) {
    return std::string(R"({"ty":2,"refId":")") + id +
           R"(","ip":0,"op":60,"st":0,"sr":1,"ks":{"p":{"a":0,"k":)" + at +
           "}}}";
  };
  show(R"({"v":"5.9.0","fr":30,"ip":0,"op":60,"w":100,"h":100,"assets":[)" +
       place("p", "one") + "," + place("q", "two") + R"(],"layers":[)" +
       layerAt("p", "[0,0]") + "," + layerAt("p", "[0,50]") + "," +
       layerAt("q", "[50,0]") + "]}");
  layer->setSize({kSize, kSize});
  // A quarter of it green, one red, and half of it blue.
  auto bands = PhImage::createSolid(80, 40, PhColor(0.0f, 0.0f, 1.0f, 1.0f));
  for (int y = 0; y < 40; ++y)
    for (int x = 0; x < 40; ++x)
      bands->setPixel(
          x, y,
          PhColor(x < 20 ? 0.0f : 1.0f, x < 20 ? 1.0f : 0.0f, 0.0f, 1.0f));
  const auto wide = texture("lottie-wide", PhColor(), 80, 40);
  wide->setImage(std::move(bands));
  const auto offered = [&] {
    Names all;
    const PhVariant list = lottie->pictureFitParameters();
    for (const PhVariant &item : *list.getAs<std::vector<PhVariant>>())
      all.push_back(item.getAs<std::map<std::string, PhVariant>>()
                        ->at("name")
                        .toString());
    return all;
  };
  EXPECT_EQ(offered(), Names{});
  lottie->setValue("one", PhVariant(wide->id()));
  EXPECT_EQ(offered(), Names{"one"});
  lottie->setValue("two", PhVariant(wide->id()));

  // In the place at x, y, 80 x 80 on the canvas.
  enum Way { Whole, Covers, Pulled };
  const auto expectAt = [&](int x, int y, Way way) {
    SCOPED_TRACE(way);
    for (const int edge : {6, 74})
      expectColour(x + 10, y + edge, way == Covers ? 1.0f : 0.0f,
                   way == Pulled ? 1.0f : 0.0f, 0.0f);
    expectColour(x + 10, y + 40, way == Covers ? 1.0f : 0.0f,
                 way == Covers ? 0.0f : 1.0f, 0.0f);
    expectColour(x + 30, y + 40, 1.0f, 0.0f, 0.0f);
    expectColour(x + 60, y + 40, 0.0f, 0.0f, 1.0f);
    // Nothing stands out.
    expectColour(x + 90, y + 40, 0.0f, 0.0f, 0.0f);
    expectColour(x + 40, y + 90, 0.0f, 0.0f, 0.0f);
  };
  const auto expect = [&](Way one, Way two) {
    draw();
    expectAt(0, 0, one);
    expectAt(0, 100, one);
    expectAt(100, 0, two);
  };
  expect(Whole, Whole);
  // The same picture in another way beside it.
  lottie->setPictureFit("one", "Fill");
  expect(Covers, Whole);
  lottie->setPictureFit("two", "Stretch");
  expect(Covers, Pulled);
  lottie->setPictureFit("two", "Fill");
  expect(Covers, Covers);
  // Another picture is put as the one before.
  const auto next = texture("lottie-next", PhColor(), 80, 40);
  next->setImage(
      PhImageOps::convert(*wide->acquireImage(), PhPixelFormat::RGBA8));
  lottie->setValue("one", PhVariant(next->id()));
  expect(Covers, Covers);
  lottie->setPictureFit("one", "nonsense");
  expect(Whole, Covers);
  lottie->setPictureFits({});
  expect(Whole, Whole);
}

// A camera or a movie in a picture's place: each frame is seen, and none is
// kept after it.
TEST_F(PhLottieLayerRender, APictureOfItMayBeLive) {
  show(openPicture());
  layer->setSize({kSize, kSize});
  const auto camera =
      texture("lottie-camera", PhColor(0.0f, 0.0f, 0.0f, 1.0f), 8, 8);
  lottie->setValue("logo", PhVariant(camera->id()));
  std::vector<std::weak_ptr<const PhImage>> frames;
  for (int i = 0; i < 40; ++i) {
    const float shade = static_cast<float>(i % 5) / 4.0f;
    // Now and then of another size.
    const int size = i % 7 == 0 ? 16 : 8;
    std::shared_ptr<const PhImage> frame = PhImage::createSolid(
        size, size, PhColor(shade, 1.0f - shade, 1.0f, 1.0f));
    frames.push_back(frame);
    camera->pushImage(std::move(frame));
    draw();
    expectColour(4, 4, shade, 1.0f - shade, 1.0f);
    expectColour(76, 76, shade, 1.0f - shade, 1.0f);
    expectColour(120, 40, 0.0f, 1.0f, 0.0f);
  }
  EXPECT_TRUE(scene.hasLiveContent());
  EXPECT_LE(std::ranges::count_if(
                frames, [](const auto &frame) { return !frame.expired(); }),
            3);
  // Nobody uses it for a layer that is not shown.
  EXPECT_TRUE(camera->isEnabled());
  layer->setActive(false);
  EXPECT_FALSE(camera->isEnabled());
  layer->setActive(true);
  draw();
  EXPECT_TRUE(camera->isEnabled());
  lottie->setValue("logo", {});
  draw();
  expectColour(4, 4, 1.0f, 0.0f, 0.0f);
  EXPECT_FALSE(scene.hasLiveContent());
}

namespace {

// Of 100 x 100, two seconds. A white knob, 20 x 20, goes over red from its left
// to its right; "far" is the last half second. Pressed, the knob goes there, or
// back; "go" leads to where "far" begins within a second.
const std::string kKnob =
    R"({"v":"5.9.0","fr":30,"ip":0,"op":60,"w":100,"h":100,)"
    R"("markers":[{"tm":45,"cm":"far","dr":15}],"layers":[)"
    R"({"ty":4,"nm":"knob","ip":0,"op":60,"st":0,"sr":1,"ks":{"p":{"a":1,)"
    R"("k":[{"t":0,"s":[10,50],"i":{"x":1,"y":1},"o":{"x":0,"y":0}},)"
    R"({"t":60,"s":[90,50]}]}},"shapes":[{"ty":"gr","it":[{"ty":"rc",)"
    R"("p":{"a":0,"k":[0,0]},"s":{"a":0,"k":[20,20]},"r":{"a":0,"k":0}},)"
    R"({"ty":"fl","c":{"a":0,"k":[1,1,1]},"o":{"a":0,"k":100}},)"
    R"({"ty":"tr"}]}]},{"ty":4,"nm":"back","ip":0,"op":60,"st":0,"sr":1,)"
    R"("ks":{},"shapes":[{"ty":"gr","it":[{"ty":"rc","p":{"a":0,)"
    R"("k":[50,50]},"s":{"a":0,"k":[100,40]},"r":{"a":0,"k":0}},)"
    R"({"ty":"fl","c":{"a":0,"k":[1,0,0]},"o":{"a":0,"k":100}},)"
    R"({"ty":"tr"}]}]}]})";
const std::string kKnobMachine =
    R"({"initial":"idle","inputs":[{"type":"Boolean","name":"on",)"
    R"("value":false},{"type":"Event","name":"go"}],"states":[)"
    R"({"type":"PlaybackState","name":"idle","animation":"","transitions":[)"
    R"({"type":"Transition","toState":"there","guards":[{"type":"Boolean",)"
    R"("inputName":"on","conditionType":"Equal","compareTo":true}]},)"
    R"({"type":"Tweened","toState":"far","duration":1,"easing":[0,0,1,1],)"
    R"("guards":[{"type":"Event","inputName":"go"}]}]},)"
    R"({"type":"PlaybackState","name":"there","animation":"a",)"
    R"("autoplay":true,"transitions":[{"type":"Transition","toState":"back",)"
    R"("guards":[{"type":"Boolean","inputName":"on","conditionType":"Equal",)"
    R"("compareTo":false}]}]},)"
    R"({"type":"PlaybackState","name":"back","animation":"","autoplay":true,)"
    R"("mode":"Reverse","transitions":[{"type":"Transition",)"
    R"("toState":"there","guards":[{"type":"Boolean","inputName":"on",)"
    R"("conditionType":"Equal","compareTo":true}]}]},)"
    R"({"type":"PlaybackState","name":"far","animation":"","segment":"far",)"
    R"("backgroundColor":65535,"entryActions":[{"type":"FireCustomEvent",)"
    R"("value":"arrived"}],"transitions":[]}],"interactions":[)"
    R"({"type":"PointerDown","layerName":"knob","actions":[)"
    R"({"type":"Toggle","inputName":"on"}]}]})";

std::string knob() {
  return zipOf({{"manifest.json", R"({"version":"2","animations":[{"id":"a"}],)"
                                  R"("stateMachines":[{"id":"m"}]})"},
                {"a/a.json", kKnob},
                {"s/m.json", kKnobMachine}});
}

} // namespace

TEST_F(PhLottieLayerRender, DoesWhatItsStateMachineSays) {
  show(knob());
  layer->setSize({kSize, kSize});
  const auto press = [&](float x) {
    PhScenePointer event;
    event.layerId = layer->id();
    event.uv = {x, 0.5f};
    event.phase = PhScenePointer::Phase::Press;
    scene.pointer(event);
    event.phase = PhScenePointer::Phase::Release;
    scene.pointer(event);
  };
  // The middle of the knob, 0 to 1.
  const auto knobAt = [&](double seconds) {
    scene.update(seconds);
    draw(seconds);
    float sum = 0.0f, moment = 0.0f;
    for (int x = 0; x < kSize; ++x) {
      const float white = image.getPixel(x, kSize / 2).g;
      sum += white;
      moment += white * (static_cast<float>(x) + 0.5f) / kSize;
    }
    return sum > 0.0f ? moment / sum : -1.0f;
  };
  draw();
  EXPECT_TRUE(lottie->hasStateMachines());
  EXPECT_EQ(lottie->stateMachineOptions(), "\tDefault (m)\n(none)\tNone\nm\tm");
  // Only while the scene plays.
  EXPECT_EQ(lottie->state(), "");
  EXPECT_FALSE(lottie->takesPointer());
  scene.start();
  EXPECT_EQ(lottie->state(), "idle");
  EXPECT_TRUE(lottie->takesPointer());
  EXPECT_FALSE(lottie->takesHover());
  EXPECT_NEAR(knobAt(0.5), 0.1f, 0.01f);
  press(0.5f); // beside it
  EXPECT_EQ(lottie->state(), "idle");
  press(0.12f);
  EXPECT_EQ(lottie->state(), "there");
  EXPECT_TRUE(lottie->input("on").toBool());
  EXPECT_NEAR(knobAt(0.5), 0.3f, 0.01f);
  press(0.12f); // where it was
  EXPECT_EQ(lottie->state(), "there");
  press(0.3f);
  EXPECT_EQ(lottie->state(), "back");
  EXPECT_NEAR(knobAt(0.25), 0.2f, 0.01f);
  EXPECT_NEAR(knobAt(2.0), 0.1f, 0.01f);
  // From outside, as well.
  lottie->setInput("on", PhVariant(true));
  EXPECT_NEAR(knobAt(1.0), 0.5f, 0.01f);
  // Held still it hears of nothing.
  lottie->pause();
  EXPECT_FALSE(lottie->isPlaying());
  press(0.5f);
  EXPECT_NEAR(knobAt(1.0), 0.5f, 0.01f);
  EXPECT_EQ(lottie->state(), "there");
  lottie->play();
  EXPECT_NEAR(knobAt(0.5), 0.7f, 0.01f);
  scene.stop();
  EXPECT_EQ(lottie->state(), "");
  draw();
  EXPECT_NEAR(knobAt(0.0), 0.1f, 0.01f);

  // Without it, it is played as it is set to.
  lottie->setStateMachine(PhLottieResource::kNone);
  scene.start();
  EXPECT_FALSE(lottie->takesPointer());
  EXPECT_NEAR(knobAt(1.0), 0.5f, 0.01f);
  // And with it again from where that says.
  lottie->setStateMachine("");
  EXPECT_NEAR(knobAt(0.0), 0.1f, 0.01f);
  EXPECT_EQ(lottie->state(), "idle");
}

TEST_F(PhLottieLayerRender, GoesFromOneStateToAnotherBySteps) {
  show(knob());
  layer->setSize({kSize, kSize});
  lottie->setLoop(false);
  draw();
  scene.start();
  scene.update(0.1);
  draw();
  lottie->fireInput("go");
  scene.update(0.5);
  draw(0.5);
  // Half of the way from 10 to 70.
  EXPECT_NEAR(image.getPixel(80, 100).g, 1.0f, 0.02f);
  EXPECT_NEAR(image.getPixel(55, 100).g, 0.0f, 0.02f);
  EXPECT_NEAR(image.getPixel(105, 100).g, 0.0f, 0.02f);
  expectColour(100, 10, 0.0f, 0.0f, 0.0f);
  EXPECT_EQ(lottie->state(), "idle");
  EXPECT_EQ(lottie->customEvent(), "");
  const auto told = PhControlBoard::find(layer->id());
  ASSERT_TRUE(told);
  EXPECT_EQ(told->reading().changes, 0u);
  scene.update(0.6);
  draw(0.6);
  EXPECT_EQ(lottie->state(), "far");
  EXPECT_EQ(lottie->customEvent(), "arrived");
  EXPECT_EQ(told->reading().changes, 1u);
  EXPECT_EQ(told->reading().value.toString(), "arrived");
  EXPECT_NEAR(image.getPixel(140, 100).g, 1.0f, 0.02f);
  expectColour(100, 10, 0.0f, 0.0f, 1.0f);
  // What it did is over with it.
  scene.stop();
  draw();
  expectColour(100, 10, 0.0f, 0.0f, 0.0f);
  EXPECT_FALSE(lottie->loop());
  EXPECT_DOUBLE_EQ(lottie->duration(), 2.0);
}

// A machine that waits in its global state plays nothing yet.
TEST_F(PhLottieLayerRender, ItsStateMachineBeginsWithAPictureThatStands) {
  show(zipOf(
      {{"manifest.json", R"({"version":"2","animations":[{"id":"a"}],)"
                         R"("stateMachines":[{"id":"m"}]})"},
       {"a/a.json", kKnob},
       {"s/m.json",
        R"({"initial":"all","inputs":[{"type":"Event","name":"go"}],)"
        R"("states":[{"type":"GlobalState","name":"all","transitions":[)"
        R"({"type":"Transition","toState":"play","guards":[)"
        R"({"type":"Event","inputName":"go"}]}]},{"type":"PlaybackState",)"
        R"("name":"play","animation":"","autoplay":true,)"
        R"("transitions":[]}]})"}}));
  draw();
  scene.start();
  scene.update(0.5);
  draw(0.5);
  EXPECT_EQ(lottie->state(), "all");
  EXPECT_DOUBLE_EQ(lottie->position(), 0.0);
  lottie->fireInput("go");
  scene.update(0.5);
  EXPECT_EQ(lottie->state(), "play");
  EXPECT_DOUBLE_EQ(lottie->position(), 0.5);
}
