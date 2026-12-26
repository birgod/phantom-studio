#include <PhEngine.hpp>
#include <command/node/PhConvertToShapesCommand.hpp>
#include <core/PhColor.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <resource/vector/PhSvgResource.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhSvgLayerComponent.hpp>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// An SVG and the Shape layers it is made into are the same picture.
namespace {

constexpr int kSize = 200;
using Picture = std::vector<uint8_t>;

class PhShapeLayersRender : public ::testing::Test {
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

  // `setUp` has what else is to be so of the layer.
  template <typename SetUp>
  void expectSame(const std::string &inner, SetUp setUp) {
    SCOPED_TRACE(inner);
    const auto file =
        std::filesystem::temp_directory_path() / "PhShapeLayersRenderTest.svg";
    std::ofstream(file) << "<svg xmlns='http://www.w3.org/2000/svg' "
                           "viewBox='0 0 100 100'>"
                        << inner << "</svg>";
    auto picture = std::make_shared<PhSvgResource>();
    picture->loadSource(file.string());
    picture->load();
    std::filesystem::remove(file);

    PhSceneComposite scene;
    PhLayer *canvas = scene.rootLayer()->createChild("Canvas");
    canvas->setSize({kSize, kSize});
    auto shown = std::make_shared<PhCanvasLayerComponent>();
    shown->setBackgroundColor(PhColor(0.6f, 0.7f, 0.8f, 1.0f));
    canvas->addComponent(shown);
    PhLayer *layer = canvas->createChild("Svg");
    layer->setSize({kSize, kSize});
    auto svg = std::make_shared<PhSvgLayerComponent>();
    svg->setPicture(PhRef<PhSvgResource>(picture));
    layer->addComponent(svg);
    auto renderer = std::make_shared<PhRendererLayerComponent>();
    layer->addComponent(renderer);
    setUp(*layer, *svg, *renderer);
    scene.load();
    double now = 0.0;
    const auto draw = [&] {
      scene.advanceContent(now += 0.1);
      scene.beginRenderEpoch();
      int width = 0, height = 0;
      const auto texture = shown->renderToTexture(width, height);
      Picture pixels(4 * kSize * kSize);
      auto commands = PhEngine::instance()
                          .findSubsystem<PhGpuServer>()
                          ->device()
                          ->acquireCommandBuffer();
      EXPECT_TRUE(texture && commands && width == kSize && height == kSize &&
                  texture->download(*commands, pixels.data()));
      return pixels;
    };
    const Picture before = draw();
    PhConvertToShapesCommand convert(layer);
    ASSERT_EQ(convert.whyNot(), "");
    EXPECT_TRUE(convert.notes().empty()) << convert.notes().front();
    convert.execute();
    const Picture after = draw();
    // At an edge the samples may lie on the other side of it, and a colour
    // half way between two levels is rounded to either.
    int off = 0;
    double sum = 0.0;
    for (size_t i = 0; i < before.size(); ++i) {
      const int by = std::abs(before[i] - after[i]);
      off += by > 70;
      sum += by > 1 ? by : 0;
    }
    EXPECT_LT(off, 8);
    EXPECT_LT(sum / static_cast<double>(before.size()), 0.08);
    convert.undo();
    EXPECT_EQ(draw(), before);
    // Not of nothing at all.
    EXPECT_NE(
        std::ranges::adjacent_find(
            before, [](uint8_t a, uint8_t b) { return std::abs(a - b) > 80; }),
        before.end());
  }
  void expectSame(const std::string &inner) {
    expectSame(inner, [](auto &...) {});
  }
};

bool PhShapeLayersRender::_engineReady = false;

} // namespace

TEST_F(PhShapeLayersRender, WhatIsInAPathAndWhatIsNot) {
  const std::string line = " stroke='navy' stroke-width='3'";
  for (const std::string &rule : {"nonzero", "evenodd"})
    for (const std::string &pen : {std::string(), line}) {
      const std::string how =
          "<path fill='red' fill-rule='" + rule + "'" + pen + " d='";
      expectSame(how + "M10 10H90V90H10ZM30 30H70V70H30ZM40 40H60V60H40Z'/>");
      expectSame(how + "M10 10H90V90H10ZM30 30V70H70V30ZM40 40H60V60H40Z'/>");
      // Across one another, and across itself.
      expectSame(how + "M10 10H60V60H10ZM40 40H90V90H40Z'/>");
      expectSame(how + "M50 5L79 95L3 39H97L21 95Z'/>");
      // Side by side: the line of one lies over the other.
      expectSame(how + "M10 10H30V30H10ZM31 10H51V30H31ZM10 50h40v40h-40z'/>");
      expectSame(how + "M10 90L50 10L90 90'/>");
    }
}

TEST_F(PhShapeLayersRender, Gradients) {
  const std::string stops = "<stop offset='.1' stop-color='red'/>"
                            "<stop offset='.8' stop-color='blue' "
                            "stop-opacity='.4'/>";
  const std::string box =
      "<rect x='5' y='20' width='90' height='50' fill='url(#g)' "
      "stroke='black' stroke-width='4'/>";
  for (const std::string &spread : {"pad", "reflect", "repeat"}) {
    expectSame("<linearGradient id='g' x1='.3' y1='.1' x2='.5' y2='.4' "
               "spreadMethod='" +
               spread + "'>" + stops + "</linearGradient>" + box);
    expectSame("<radialGradient id='g' cx='0' cy='0' r='1' "
               "gradientTransform='translate(.5 .5) rotate(30) scale(.4 .2)' "
               "spreadMethod='" +
               spread + "'>" + stops + "</radialGradient>" + box);
    // Lit from one side, and wider one way.
    expectSame("<radialGradient id='g' fx='.3' fy='.4' r='.3' "
               "spreadMethod='" +
               spread + "'>" + stops + "</radialGradient>" + box);
    // So often that no list of colours holds it.
    expectSame("<linearGradient id='g' x2='.05' spreadMethod='" + spread +
               "'>" + stops + "</linearGradient>" + box);
  }
  expectSame("<radialGradient id='g' fx='.7' fy='.6' fr='.15' "
             "gradientTransform='rotate(20) skewX(30)'>" +
             stops + "</radialGradient>" + box);
  expectSame("<radialGradient id='g' fx='.2'>" + stops +
             "</radialGradient><path d='M10 80Q50 -40 90 80' fill='none' "
             "stroke='url(#g)' stroke-width='12'/>");
  expectSame("<linearGradient id='g'>" + stops +
             "</linearGradient><path d='M10 80Q50 -40 90 80' fill='none' "
             "stroke='url(#g)' stroke-width='8' stroke-linecap='round'/>");
}

TEST_F(PhShapeLayersRender, LinesOfEveryKind) {
  expectSame("<path d='M10 20H90M10 50C30 20 60 90 90 50' fill='none' "
             "stroke='black' stroke-width='4' stroke-dasharray='8 5' "
             "stroke-dashoffset='3'/><circle cx='50' cy='80' r='12' "
             "fill='pink' stroke='red' stroke-dasharray='4'/>");
  expectSame("<path d='M20 20h.01M50 20h0M80 20z' stroke='black' "
             "stroke-width='10' stroke-linecap='round'/><path d='M10 60H90' "
             "stroke='red' stroke-width='6' stroke-dasharray='0 12' "
             "stroke-linecap='round'/>");
  expectSame("<path d='M20 20L80 80M80 20L20 80' stroke='red' "
             "stroke-width='14' stroke-opacity='.5'/>");
  expectSame("<path d='M10 50H90H40V80V20' fill='none' stroke='red' "
             "stroke-width='12' stroke-linejoin='round'/>");
  expectSame("<g transform='translate(50 50) rotate(25) scale(2 .6)'>"
             "<circle r='18' fill='orange' stroke='black' "
             "stroke-width='6'/></g>");
  expectSame("<g transform='translate(50 50) skewX(35)'><rect x='-20' y='-20' "
             "width='40' height='40' stroke='red' stroke-width='6'/></g>");
}

TEST_F(PhShapeLayersRender, GroupsClipsMasksAndBlurs) {
  const std::string two = "<rect x='10' y='10' width='50' height='50' "
                          "fill='red'/><rect x='40' y='40' width='50' "
                          "height='50' fill='blue'/>";
  expectSame("<g opacity='.5'>" + two + "</g>");
  expectSame("<circle cx='50' cy='50' r='30' fill='red' stroke='blue' "
             "stroke-width='14' opacity='.5'/>");
  expectSame("<clipPath id='d'><rect width='50' height='100'/></clipPath>"
             "<clipPath id='c' clip-path='url(#d)'><circle cx='50' cy='50' "
             "r='30'/><rect width='30' height='30'/></clipPath>"
             "<g clip-path='url(#c)'>" +
             two + "</g>");
  expectSame("<linearGradient id='g'><stop offset='0' stop-color='black'/>"
             "<stop offset='1' stop-color='white'/></linearGradient>"
             "<mask id='m'><rect width='100' height='100' fill='url(#g)'/>"
             "</mask><clipPath id='c'><rect y='30' width='100' height='40'/>"
             "</clipPath><g mask='url(#m)' clip-path='url(#c)' opacity='.8'>" +
             two + "</g>");
  expectSame("<filter id='f' x='-1' y='-1' width='3' height='3'>"
             "<feGaussianBlur stdDeviation='4'/></filter>"
             "<g filter='url(#f)' opacity='.7'>" +
             two + "</g>");
  // Cut off where the page ends.
  expectSame("<circle cx='100' cy='100' r='60' fill='red'/>");
}

TEST_F(PhShapeLayersRender, WhatTheLayerMakesOfIt) {
  const std::string two = "<rect x='10' y='10' width='50' height='50' "
                          "fill='red'/><circle cx='50' cy='50' r='30'/>";
  expectSame(two, [](PhLayer &layer, auto &, auto &) {
    layer.setOpacity(0.5f);
    layer.setSize({150.0f, 90.0f});
    layer.setRotation(20.0f);
  });
  expectSame(two + "<circle cx='100' cy='100' r='60' fill='red'/>",
             [](PhLayer &layer, auto &, auto &) {
               layer.setPivot({0.0f, 0.8f});
               layer.setPosition({-90.0f, 40.0f});
               layer.setRotation(10.0f);
             });
  expectSame(two, [](auto &, PhSvgLayerComponent &svg,
                     PhRendererLayerComponent &renderer) {
    svg.setSingleColor(true);
    svg.setColor(PhColor(1.0f, 0.5f, 0.0f, 0.6f));
    renderer.setTint(PhColor(0.5f, 1.0f, 1.0f, 1.0f));
  });
  for (const auto mode : {PhBlendMode2d::Additive, PhBlendMode2d::Multiply})
    expectSame(two, [&](auto &, auto &, PhRendererLayerComponent &renderer) {
      renderer.setBlendMode(mode);
    });
  // One that is there already is not cut by the page.
  expectSame("<circle cx='100' cy='100' r='60' fill='red'/>",
             [](PhLayer &layer, auto &, auto &) {
               PhLayer *other = layer.createChild("Other");
               other->setSize({40.0f, 40.0f});
               other->setPosition({-90.0f, 0.0f});
               other->addComponent(
                   std::make_shared<PhRendererLayerComponent>());
             });
}
