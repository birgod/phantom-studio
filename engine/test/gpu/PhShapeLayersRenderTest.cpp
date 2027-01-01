#include <PhEngine.hpp>
#include <command/node/PhConvertToShapesCommand.hpp>
#include <core/PhColor.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <resource/font/PhFileFontResource.hpp>
#include <resource/vector/PhSvgResource.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhSvgLayerComponent.hpp>
#include <scene/composite/components/PhTextAnimatorLayerComponent.hpp>
#include <scene/composite/components/PhTextLayerComponent.hpp>
#include <scene/composite/components/PhTextOutlineLayerComponent.hpp>
#include "PhCanvasPixels.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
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
    auto svg = std::make_shared<PhSvgLayerComponent>();
    svg->setPicture(PhRef<PhSvgResource>(picture));
    expectSameOf(svg, 0.08, [&](PhLayer &layer, auto &renderer) {
      layer.setSize({kSize, kSize});
      setUp(layer, *svg, renderer);
    });
  }
  // What `drawn` has on the layer, before and after it is made into shapes,
  // each value off by so much at most on average.
  template <typename SetUp>
  void expectSameOf(std::shared_ptr<PhLayerComponent> drawn, double mostOff,
                    SetUp setUp) {
    PhSceneComposite scene;
    PhLayer *canvas = scene.rootLayer()->createChild("Canvas");
    canvas->setSize({kSize, kSize});
    auto shown = std::make_shared<PhCanvasLayerComponent>();
    shown->setBackgroundColor(PhColor(0.6f, 0.7f, 0.8f, 1.0f));
    canvas->addComponent(shown);
    PhLayer *layer = canvas->createChild("Drawn");
    layer->addComponent(std::move(drawn));
    auto renderer = std::make_shared<PhRendererLayerComponent>();
    layer->addComponent(renderer);
    setUp(*layer, *renderer);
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
                  phDownload8Bits(*commands, *texture, pixels.data()));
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
    EXPECT_LT(sum / static_cast<double>(before.size()), mostOff);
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

  // A text in the first of the fonts there is, on a layer.
  template <typename SetUp>
  void expectSameText(const std::string &what,
                      std::initializer_list<const char *> fonts, SetUp setUp) {
    SCOPED_TRACE(what);
    for (const char *path : fonts)
      if (std::filesystem::exists(path)) {
        auto font = std::make_shared<PhFileFontResource>();
        font->setSourcePath(path);
        auto text = std::make_shared<PhTextLayerComponent>();
        text->setFont(PhRef<PhFontResource>(font));
        text->setColor(PhColor(0.9f, 0.1f, 0.1f, 1.0f));
        text->setText(what);
        text->setFontSize(50);
        // A text is triangles, and shapes are paths: their edges are smoothed
        // another way.
        expectSameOf(text, 0.6,
                     [&](PhLayer &layer, auto &) { setUp(layer, *text); });
        return;
      }
    std::cout << "no font for " << what << '\n';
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

TEST_F(PhShapeLayersRender, Texts) {
  using Text = PhTextLayerComponent;
  using Animator = PhTextAnimatorLayerComponent;
  const auto latin = {"C:/Windows/Fonts/arial.ttf",
                      "/usr/share/fonts/TTF/DejaVuSans.ttf",
                      "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                      "/System/Library/Fonts/Supplemental/Arial.ttf"};
  const auto japanese = {"C:/Windows/Fonts/YuGothB.ttc",
                         "C:/Windows/Fonts/meiryo.ttc",
                         "/usr/share/fonts/opentype/noto/NotoSansCJK-Bold.ttc"};
  const auto asItIs = [](PhLayer &, Text &) {};
  expectSameText("Boi%8&\nAgQj;", latin, asItIs);
  expectSameText("映像を\n魅せる", japanese, asItIs);
  // Whose letters are of parts that lie over one another.
  const auto variable = {"C:/Windows/Fonts/SegUIVar.ttf",
                         "C:/Windows/Fonts/bahnschrift.ttf"};
  for (const bool isBehind : {true, false}) {
    const auto lined = [&](PhLayer &layer, Text &text) {
      text.setOutlineWidth(5.0f);
      text.setOutlineColor(PhColor(0.0f, 0.1f, 0.5f, 1.0f));
      text.setOutlineBehind(isBehind);
      text.setAlign(PhTextAlign::Center);
      layer.setRotation(12.0f);
    };
    expectSameText("Aft&\nRtW4", latin, lined);
    expectSameText("Aft&\nRtW4", variable, lined);
  }
  // Several lines around one another, with what is done to each letter.
  expectSameText("Rim", latin, [](PhLayer &layer, Text &text) {
    text.setOutlineWidth(4.0f);
    text.setOutlineColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    for (const auto fill : {Text::Fill::Solid, Text::Fill::Linear}) {
      auto around = std::make_shared<PhTextOutlineLayerComponent>();
      around->setLineWidth(8.0f);
      around->setLineColor(PhColor(0.0f, 0.4f, 0.8f, 1.0f));
      around->setPaint(fill);
      layer.addComponent(around);
    }
    auto animator = std::make_shared<Animator>();
    animator->setSelection(Animator::Selection::Range);
    animator->setFalloff(Animator::Falloff::RampUp);
    animator->setPosition({0.0f, 24.0f});
    animator->setRotation(40.0f);
    layer.addComponent(animator);
  });
  // And moved aside, with what is done to each letter and without.
  using Outline = PhTextOutlineLayerComponent;
  for (const auto style : {Outline::Style::Line, Outline::Style::Shadow,
                           Outline::Style::Extrusion})
    for (const bool isAnimated : {false, true}) {
      SCOPED_TRACE(static_cast<int>(style));
      SCOPED_TRACE(isAnimated);
      expectSameText("Rim", latin, [&](PhLayer &layer, Text &text) {
        text.setOutlineWidth(4.0f);
        text.setOutlineColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
        for (const auto fill : {Text::Fill::Solid, Text::Fill::Linear}) {
          auto around = std::make_shared<Outline>();
          around->setLineWidth(fill == Text::Fill::Solid ? 0.0f : 6.0f);
          around->setLineColor(PhColor(0.0f, 0.4f, 0.8f, 1.0f));
          around->setPaint(fill);
          around->setStyle(style);
          around->setOffset({9.0f, -6.0f});
          layer.addComponent(around);
        }
        if (!isAnimated)
          return;
        auto animator = std::make_shared<Animator>();
        animator->setSelection(Animator::Selection::Range);
        animator->setFalloff(Animator::Falloff::RampUp);
        animator->setPosition({0.0f, 24.0f});
        animator->setRotation(40.0f);
        animator->setMasked(true);
        layer.addComponent(animator);
      });
    }
  // See-through they are as one, also where the letters lie close together.
  for (const auto style : {Outline::Style::Line, Outline::Style::Shadow,
                           Outline::Style::Extrusion}) {
    SCOPED_TRACE(static_cast<int>(style));
    expectSameText("MWM", latin, [&](PhLayer &layer, Text &text) {
      text.setLetterSpacing(-0.1f);
      auto around = std::make_shared<Outline>();
      around->setLineWidth(8.0f);
      around->setLineColor(PhColor(0.0f, 0.1f, 0.3f, 0.5f));
      around->setStyle(style);
      around->setOffset({9.0f, -6.0f});
      layer.addComponent(around);
    });
  }
  expectSameText("縦「書」\nだ。12", japanese, [](PhLayer &layer, Text &text) {
    text.setVertical(true);
    text.setFontSize(36);
    layer.setPivot({0.2f, 0.9f});
    layer.setPosition({-40.0f, 60.0f});
  });
  // Moved, recoloured, faded and half behind an edge, each letter by itself.
  expectSameText("Moving", latin, [](PhLayer &layer, Text &) {
    auto animator = std::make_shared<Animator>();
    animator->setSelection(Animator::Selection::Range);
    animator->setFalloff(Animator::Falloff::RampUp);
    animator->setPosition({0.0f, 24.0f});
    animator->setRotation(40.0f);
    animator->setRecolors(true);
    animator->setColor(PhColor(0.0f, 0.2f, 1.0f, 1.0f));
    animator->setOpacity(0.5f);
    animator->setMasked(true);
    layer.addComponent(animator);
  });
}

// Letters with a gradient over all of them, and with what is done to each.
TEST_F(PhShapeLayersRender, TextsWithAGradient) {
  using Text = PhTextLayerComponent;
  using Animator = PhTextAnimatorLayerComponent;
  const auto latin = {"C:/Windows/Fonts/arialbd.ttf",
                      "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
                      "/System/Library/Fonts/Supplemental/Arial Bold.ttf"};
  const auto filled = [](Text &text, Text::Fill fill) {
    text.setFill(fill);
    text.setFillGradient(PhGradient({{0.0f, PhColor(1.0f, 0.9f, 0.1f, 1.0f)},
                                     {0.5f, PhColor(0.9f, 0.1f, 0.2f, 1.0f)},
                                     {1.0f, PhColor(0.1f, 0.2f, 1.0f, 0.7f)}}));
  };
  for (const auto fill :
       {Text::Fill::Linear, Text::Fill::Radial, Text::Fill::Angular}) {
    SCOPED_TRACE(static_cast<int>(fill));
    expectSameText("Hue\nMix", latin, [&](PhLayer &layer, Text &text) {
      filled(text, fill);
      text.setGradientStart({0.4f, 0.6f});
      text.setGradientEnd({0.9f, 0.2f});
      if (fill == Text::Fill::Linear)
        text.setGradientSpread(Text::Spread::Reflect);
      if (fill == Text::Fill::Radial)
        text.setGradientFocus({0.3f, 0.2f});
      text.setGradientAspect(0.7f);
      text.setGradientOffset(0.35f);
      layer.setRotation(12.0f);
    });
    // The line around them has its own, and each its part of that as well.
    for (const bool isBehind : {true, false})
      expectSameText("Rim", latin, [&](PhLayer &layer, Text &text) {
        filled(text, Text::Fill::Linear);
        text.setOutlineWidth(9.0f);
        text.setOutlineBehind(isBehind);
        text.setOutlineFill(fill);
        text.setOutlineGradient(
            PhGradient({{0.0f, PhColor(0.1f, 0.9f, 0.4f, 1.0f)},
                        {1.0f, PhColor(0.3f, 0.0f, 0.6f, 1.0f)}}));
        text.setOutlineGradientEnd({0.9f, 0.2f});
        text.setOutlineGradientAspect(0.7f);
        text.setOutlineGradientOffset(0.35f);
        text.setOutlineGradientSpread(Text::Spread::Reflect);
        auto animator = std::make_shared<Animator>();
        animator->setSelection(Animator::Selection::Range);
        animator->setFalloff(Animator::Falloff::RampUp);
        animator->setPosition({0.0f, 24.0f});
        animator->setRotation(40.0f);
        animator->setRecolorsOutline(true);
        animator->setOutlineColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
        layer.addComponent(animator);
      });
    // Each takes its part of it along.
    expectSameText("Moving", latin, [&](PhLayer &layer, Text &text) {
      filled(text, fill);
      auto animator = std::make_shared<Animator>();
      animator->setSelection(Animator::Selection::Range);
      animator->setFalloff(Animator::Falloff::RampUp);
      animator->setPosition({0.0f, 24.0f});
      animator->setRotation(40.0f);
      animator->setRecolors(true);
      animator->setColor(PhColor(0.0f, 1.0f, 0.3f, 1.0f));
      animator->setOpacity(0.5f);
      layer.addComponent(animator);
      layer.getComponent<PhRendererLayerComponent>()->setTint(
          PhColor(1.0f, 0.6f, 0.8f, 0.9f));
    });
  }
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
