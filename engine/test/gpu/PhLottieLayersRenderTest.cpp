#include <PhEngine.hpp>
#include <command/node/PhConvertToShapesCommand.hpp>
#include <core/PhColor.hpp>
#include <font/PhFontSystem.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <resource/vector/PhLottieResource.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhLottieLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhTimelineLayerComponent.hpp>
#include "PhCanvasPixels.hpp"

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// A Lottie animation and the Shape layers it is made into are the same picture
// at any moment.
namespace {

constexpr int kSize = 200;
constexpr double kLength = 2.0;
using Picture = std::vector<uint8_t>;

// Of one key to the next, eased, over the first half and back.
std::string keys(const std::string &a, const std::string &b) {
  const std::string ease = R"(,"i":{"x":0.4,"y":1},"o":{"x":0.7,"y":0}})";
  return R"({"a":1,"k":[{"t":0,"s":[)" + a + "]" + ease + R"(,{"t":30,"s":[)" +
         b + "]" + ease + R"(,{"t":60,"s":[)" + a + "]}]}";
}
std::string layer(const std::string &by, const std::string &shapes,
                  const std::string &more = {}) {
  return R"({"ty":4,"nm":"a","ip":0,"op":60,"st":0,"ks":{)" + by +
         R"(},"shapes":[)" + shapes + "]" + more + "}";
}
std::string group(const std::string &items, const std::string &by) {
  return R"({"ty":"gr","it":[)" + items + R"(,{"ty":"tr",)" + by + "}]}";
}
std::string box(int x, int y, int width, int height) {
  return R"({"ty":"rc","p":{"k":[)" + std::to_string(x) + "," +
         std::to_string(y) + R"(]},"s":{"k":[)" + std::to_string(width) + "," +
         std::to_string(height) + R"(]},"r":{"k":0}})";
}
std::string fill(const std::string &color) {
  return R"({"ty":"fl","c":{"k":[)" + color + R"(]},"o":{"k":100}})";
}
const std::string kLine =
    R"({"ty":"st","c":{"k":[0,0,0.5]},"o":{"k":100},"w":{"k":5},"lj":2})";
const std::string kMiddle = R"("p":{"k":[50,50]})";

class PhLottieLayersRender : public ::testing::Test {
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

  // `most`: of the numbers of a picture, how many may be quite others. `notes`:
  // how much is said of what is another then.
  void expectSame(const std::string &layers, const std::string &more = {},
                  int most = 24, size_t notes = 0) {
    SCOPED_TRACE(layers);
    const auto file =
        std::filesystem::temp_directory_path() / "PhLottieLayersRender.json";
    std::ofstream(file) << R"({"fr":30,"ip":0,"op":60,"w":100,"h":100,)" << more
                        << R"("layers":[)" << layers << "]}";
    auto animation = std::make_shared<PhLottieResource>();
    animation->loadSource(file.string());
    animation->load();
    std::filesystem::remove(file);
    ASSERT_TRUE(animation->file());

    PhSceneComposite scene;
    PhLayer *canvas = scene.rootLayer()->createChild("Canvas");
    canvas->setSize({kSize, kSize});
    auto shown = std::make_shared<PhCanvasLayerComponent>();
    shown->setBackgroundColor(PhColor(0.6f, 0.7f, 0.8f, 1.0f));
    canvas->addComponent(shown);
    PhLayer *on = canvas->createChild("Lottie");
    on->setSize({kSize, kSize});
    on->setPivot({0.2f, 0.9f});
    on->setPosition({-0.3f * kSize, 0.4f * kSize});
    auto lottie = std::make_shared<PhLottieLayerComponent>();
    lottie->setAnimation(PhRef<PhLottieResource>(animation));
    on->addComponent(lottie);
    on->addComponent(std::make_shared<PhRendererLayerComponent>());
    scene.load();
    lottie->pause();
    double now = 0.0;
    const auto draw = [&] {
      scene.advanceContent(now += 1e-3);
      scene.beginRenderEpoch();
      int width = 0, height = 0;
      const auto texture = shown->renderToTexture(width, height);
      Picture pixels(4 * kSize * kSize);
      auto commands = PhEngine::instance()
                          .findSubsystem<PhGpuServer>()
                          ->device()
                          ->acquireCommandBuffer();
      EXPECT_TRUE(texture && commands && width == kSize && height == kSize &&
                  phDownload8Bits(*commands, *texture, pixels.data()));
      return pixels;
    };
    const std::vector<double> moments{0.0, 0.21, 0.5, 0.77, 1.0, 1.4, 1.9};
    std::vector<Picture> before;
    for (const double at : moments) {
      lottie->seek(at);
      before.push_back(draw());
    }
    lottie->seek(moments.back());

    PhConvertToShapesCommand convert(on);
    ASSERT_EQ(convert.whyNot(), "");
    EXPECT_EQ(convert.notes().size(), notes);
    convert.execute();
    const auto expectNear = [&](const Picture &is, const Picture &was,
                                double at) {
      SCOPED_TRACE(at);
      // At an edge the samples may lie on the other side of it.
      int off = 0;
      double sum = 0.0;
      for (size_t i = 0; i < was.size(); ++i) {
        const int by = std::abs(is[i] - was[i]);
        off += by > 70;
        sum += by;
      }
      EXPECT_LT(off, most);
      EXPECT_LT(sum / static_cast<double>(was.size()), most > 24 ? 0.5 : 0.25);
    };
    // Left where the animation was.
    expectNear(draw(), before.back(), -1.0);
    auto *timeline = on->getComponent<PhTimelineLayerComponent>();
    ASSERT_TRUE(timeline);
    EXPECT_NEAR(timeline->timeline().duration(), kLength, 1e-9);
    bool moves = false;
    for (size_t i = 0; i < moments.size(); ++i) {
      timeline->setTime(moments[i]);
      timeline->evaluateNow();
      expectNear(draw(), before[i], moments[i]);
      moves |= before[i] != before[0];
    }
    EXPECT_TRUE(moves);
  }
};

bool PhLottieLayersRender::_engineReady = false;

const std::string kTurning = kMiddle + R"(,"r":)" + keys("0", "120");

} // namespace

TEST_F(PhLottieLayersRender, WhatMovesALayerAndWhatIsInIt) {
  const std::string red = box(0, 0, 40, 20) + "," + fill("1,0,0");
  expectSame(layer(kTurning + R"(,"s":)" + keys("100,100", "50,150"), red));
  expectSame(layer(R"("p":{"k":[50,50]},"a":)" + keys("0,0", "20,-10") +
                       R"(,"r":{"k":30})",
                   red));
  expectSame(layer(kMiddle + R"(,"sa":{"k":20},"sk":)" + keys("0", "40"), red));
  // On its way along a curve, slowly: how long that is ThorVG only guesses.
  expectSame(
      layer(
          R"("p":{"a":1,"k":[{"t":0,"s":[20,20],"to":[30,0],"ti":[0,-30],)"
          R"("i":{"x":0.4,"y":1},"o":{"x":0.7,"y":0}},{"t":60,"s":[80,80]}]})",
          red),
      {}, 600);
  // One in another, and one between them.
  const std::string outer = layer(kTurning, red, R"(,"ind":1)"),
                    inner = layer(R"("p":)" + keys("0,30", "30,0"),
                                  box(0, 0, 10, 10) + "," + fill("0,0,1"),
                                  R"(,"ind":2,"parent":1)"),
                    other =
                        layer(kMiddle, box(5, 5, 30, 30) + "," + fill("0,1,0"));
  expectSame(inner + "," + outer);
  expectSame(inner + "," + other + "," + outer);
}

// In a font this computer has.
TEST_F(PhLottieLayersRender, Texts) {
  const auto font = PhFontSystem::find("", "Arial", "Regular");
  if (!font || font->family != "Arial")
    GTEST_SKIP() << "no Arial on this computer";
  const std::string fonts =
      R"("fonts":{"list":[{"fName":"F","fFamily":"Arial","fStyle":"Regular"}]},)";
  const auto text = [](const std::string &by, const std::string &said,
                       const std::string &more = {}) {
    return R"({"ty":5,"ip":0,"op":60,"st":0,"ks":{)" + by +
           R"(},"t":{"d":{"k":[{"t":0,"s":{"f":"F","fc":[0.6,0,0.2],)" + said +
           "}}" + more + "]}}}";
  };
  expectSame(text(kTurning, R"("s":24,"j":0,"t":"Text")"), fonts, 100);
  expectSame(
      text(kTurning + R"(,"a":{"k":[10,-5]},"s":)" + keys("100,100", "50,150"),
           R"("s":18.6,"j":2,"lh":20,"t":"One\rThree")"),
      fonts, 100);
  expectSame(
      text(R"("p":)" + keys("80,20", "95,60") + R"(,"o":)" + keys("100", "30"),
           R"("s":15,"j":1,"lh":18,"t":"One\rThree")"),
      fonts, 100);
  expectSame(text(kTurning, R"("s":12,"j":0,"lh":14,"t":"In a box that is )"
                            R"(narrow","ps":[-25,-20],"sz":[50,60])"),
             fonts, 100, 1);
  expectSame(text(kTurning, R"("s":30,"j":2,"t":"A")",
                  R"(,{"t":20,"s":{"f":"F","fc":[0,0,1],"s":24,"j":2,)"
                  R"("t":"BC"}})"),
             fonts, 100);
  // With a line over or under them.
  for (const char *over : {"true", "false"})
    expectSame(text(kTurning, R"("s":40,"j":2,"sc":[0,0.4,1],"sw":3,"of":)" +
                                  std::string(over) + R"(,"t":"Rag")"),
               fonts, 100);
  expectSame(text(kMiddle + R"(,"o":)" + keys("100", "20"),
                  R"("s":38.4,"j":2,"sc":[0,0.4,1],"sw":4,"t":"Bo")"),
             fonts, 100);
}

TEST_F(PhLottieLayersRender, WhatFades) {
  const std::string red = box(-10, 0, 30, 20) + "," + fill("1,0,0"),
                    blue = box(10, 5, 30, 20) + "," + fill("0,0,1");
  const std::string fade = kMiddle + R"(,"o":)" + keys("100", "20");
  const std::string turned = R"("r":{"k":30},"s":{"k":[100,60]})";
  expectSame(
      layer(fade + R"(,"s":{"k":[60,90]},"r":{"k":15})", group(red, turned)));
  expectSame(layer(fade, group(red, turned) + "," + group(blue, turned)));
  expectSame(layer(fade, red + "," + kLine));
}

// Lines, gradients and copies from outside of a group that moves.
TEST_F(PhLottieLayersRender, WhatIsAroundAMovingGroup) {
  const std::string gradient =
      R"({"ty":"gf","t":1,"o":{"k":100},"s":{"k":[-30,0]},"e":{"k":[30,10]},)"
      R"("g":{"p":2,"k":{"k":[0,1,0,0,1,0,0,1]}}})";
  const std::string copies =
      R"({"ty":"rp","c":{"k":5},"o":{"k":0},"m":1,"tr":{"p":{"k":[0,0]},)"
      R"("a":{"k":[0,0]},"s":{"k":[100,100]},"r":{"k":72},"so":{"k":100},)"
      R"("eo":{"k":100}}})";
  const std::string turned = R"("p":)" + keys("0,0", "20,10") + R"(,"r":)" +
                             keys("0", "100"),
                    stretched =
                        R"("p":{"k":[5,0]},"s":)" + keys("100,100", "-60,140");
  for (const std::string &by : {turned, stretched}) {
    expectSame(layer(kMiddle, group(box(0, 0, 40, 20), by) + "," + gradient));
    expectSame(layer(kMiddle, group(box(0, 0, 40, 20), by) + "," + kLine + "," +
                                  fill("1,1,0")));
    expectSame(
        layer(kMiddle, group(box(0, -30, 10, 20) + "," + fill("1,0,0"), by) +
                           "," + copies));
    expectSame(layer(
        kMiddle,
        group(group(R"({"ty":"el","p":{"k":[0,-25]},"s":{"k":[16,12]}},)" +
                        fill("1,0,0"),
                    turned),
              by) +
            "," + copies));
  }
}

// Lit from one side, also in a group that is stretched.
TEST_F(PhLottieLayersRender, RadialGradients) {
  const auto gradient = [](const std::string &how,
                           const std::string &type = "2") {
    return R"({"ty":"gf","t":)" + type + R"(,"o":{"k":100},)" + how +
           R"(,"g":{"p":2,"k":{"k":[0,1,0.9,0.2,1,0,0.1,0.8]}}})";
  };
  const std::string ball = R"({"ty":"el","p":{"k":[0,0]},"s":{"k":[70,60]}})";
  // To the right: how far that is another way ThorVG only guesses.
  const std::string still = R"("s":{"k":[-5,5]},"e":{"k":[28,5]})";
  const std::string lit = R"(,"h":{"k":60},"a":{"k":70})";
  expectSame(layer(kTurning, ball + "," + gradient(still + lit)));
  expectSame(
      layer(kMiddle, ball + "," +
                         gradient(still + R"(,"h":)" + keys("-80", "80") +
                                  R"(,"a":{"k":-40})")));
  expectSame(layer(kMiddle, ball + "," +
                                gradient(R"("s":)" + keys("-10,0", "10,0") +
                                         R"(,"e":{"k":[40,0]},"h":{"k":50},)" +
                                         R"("a":)" + keys("0", "180"))));
  // A line from outside keeps the group from being a layer that is stretched.
  // It is not seen: ThorVG would stretch it too.
  const std::string line =
      R"({"ty":"st","c":{"k":[0,0,0]},"o":{"k":0},"w":{"k":5},"lj":2})";
  const std::string mirrored = R"("p":{"k":[5,0]},"s":{"k":[-100,100]})",
                    stretched = R"("p":{"k":[5,0]},"s":{"k":[90,-50]},)"
                                R"("r":{"k":30})",
                    stretching =
                        R"("r":{"k":-20},"s":)" + keys("100,60", "60,120");
  for (const std::string &by : {mirrored, stretched, stretching})
    for (const std::string &type : {"1", "2"})
      expectSame(
          layer(kTurning, group(ball + "," + gradient(still + lit, type), by) +
                              "," + line));
}

TEST_F(PhLottieLayersRender, OutlinesThatChange) {
  const std::string shape =
      R"({"ty":"sh","ks":{"a":1,"k":[{"t":0,"i":{"x":0.4,"y":1},)"
      R"("o":{"x":0.7,"y":0},"s":[{"c":true,"v":[[-20,-20],[20,-20],[0,25]],)"
      R"("i":[[0,0],[-10,-10],[0,0]],"o":[[10,-10],[0,0],[0,0]]}]},)"
      R"({"t":60,"s":[{"c":true,"v":[[-30,0],[30,-10],[10,35]],)"
      R"("i":[[0,0],[0,0],[5,5]],"o":[[0,0],[0,0],[-5,5]]}]}]}})";
  expectSame(layer(kMiddle, shape + "," + kLine + "," + fill("1,0.5,0")));
  // A hole in it.
  expectSame(layer(kMiddle, R"({"ty":"rc","p":{"k":[0,0]},"r":{"k":0},"s":)" +
                                keys("70,70", "50,60") + "}," +
                                box(0, 0, 20, 20) +
                                R"(,{"ty":"fl","r":2,"c":{"k":[1,0,0]},)"
                                R"("o":{"k":100}})"));
  expectSame(layer(kMiddle, box(0, 0, 60, 40) + "," + kLine +
                                R"(,{"ty":"tm","m":1,"s":{"k":10},"e":)" +
                                keys("20", "90") + R"(,"o":{"k":45}})"));
  expectSame(layer(kMiddle, box(0, 0, 60, 40) + R"(,{"ty":"rd","r":)" +
                                keys("0", "18") + "}," + fill("1,0,0")));
}

TEST_F(PhLottieLayersRender, MattesMasksAndCompositions) {
  const std::string big = box(0, 0, 80, 60) + "," + fill("1,0,0"),
                    small = box(0, 0, 30, 30) + "," + fill("1,1,1");
  for (const char *mode : {"1", "2", "3", "4"})
    expectSame(layer(kTurning, small, R"(,"td":1)") + "," +
               layer(kMiddle, big, std::string(R"(,"tt":)") + mode));
  expectSame(
      layer(kTurning, big,
            R"(,"hasMask":true,"masksProperties":[{"mode":"a","o":{"k":100},)"
            R"("pt":{"k":{"c":true,"v":[[-30,-20],[25,-20],[0,30]],)"
            R"("i":[[0,0],[0,0],[0,0]],"o":[[0,0],[0,0],[0,0]]}}}])"));
  // Half as fast, later, and larger than its page.
  expectSame(
      R"({"ty":0,"refId":"c","ip":5,"op":50,"st":5,"sr":2,"w":60,"h":60,)"
      R"("ks":{"p":{"k":[50,50]},"a":{"k":[30,30]},"r":{"k":20}}})",
      R"("assets":[{"id":"c","layers":[)" +
          layer(R"("p":)" + keys("10,30", "50,30"), big) + "]}],");
}