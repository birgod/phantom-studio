#include <codec/vector/PhSvg.hpp>
#include <command/node/PhConvertToShapesCommand.hpp>
#include <resource/font/PhFileFontResource.hpp>
#include <resource/vector/PhSvgResource.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/PhShapeLayers.hpp>
#include <scene/composite/components/PhBlurLayerComponent.hpp>
#include <scene/composite/components/PhGroupLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhShapeLayerComponent.hpp>
#include <scene/composite/components/PhShapeModifierLayerComponents.hpp>
#include <scene/composite/components/PhShapePartLayerComponents.hpp>
#include <scene/composite/components/PhSvgLayerComponent.hpp>
#include <scene/composite/components/PhTextAnimatorLayerComponent.hpp>
#include <scene/composite/components/PhTextLayerComponent.hpp>

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// What an SVG is made of as layers to edit. That they look the same is
// PhShapeLayersRenderTest's.
namespace {

using Kind = PhShapeLayerComponent::Kind;
using Fill = PhShapeLayerComponent::Fill;

std::string svgOf(const std::string &inner) {
  return "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 100 100'>" +
         inner + "</svg>";
}

// On a layer of 200 x 200: 2 pixels a unit.
PhShapeLayers::Made made(const std::string &inner,
                         PhShapeLayers::How how = {}) {
  const PhSvg::Result read = PhSvg::read(svgOf(inner));
  EXPECT_TRUE(read.document) << read.error;
  how.size = {200.0f, 200.0f};
  return PhShapeLayers::make(*read.document, how);
}

PhShapeLayerComponent &shapeOn(const PhLayer &layer) {
  auto *shape = layer.getComponent<PhShapeLayerComponent>();
  EXPECT_TRUE(shape) << layer.name();
  return *shape;
}

void expectAt(const PhVector2f &is, float x, float y, float off = 0.01f) {
  EXPECT_NEAR(is.x(), x, off);
  EXPECT_NEAR(is.y(), y, off);
}

} // namespace

TEST(PhShapeLayers, PlainShapesArePlainOnes) {
  const auto all = made("<rect id='Box' x='10' y='20' width='30' height='10' "
                        "fill='#ff0000'/>"
                        "<ellipse cx='70' cy='60' rx='20' ry='10' fill='none' "
                        "stroke='blue' stroke-width='3'/>"
                        "<path d='M0 0H20L10 20Z'/>");
  ASSERT_EQ(all.layers.size(), 3u);
  EXPECT_FALSE(all.page);
  EXPECT_TRUE(all.notes.empty());

  const PhLayer &box = *all.layers[0];
  EXPECT_EQ(box.name(), "Box");
  EXPECT_EQ(shapeOn(box).kind(), Kind::Rectangle);
  EXPECT_EQ(shapeOn(box).fill(), Fill::Solid);
  EXPECT_EQ(shapeOn(box).fillColor(), PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  EXPECT_EQ(shapeOn(box).lineWidth(), 0.0f);
  expectAt(box.size(), 60.0f, 20.0f);
  expectAt(box.position(), -50.0f, 50.0f); // from the middle, Y up

  const PhLayer &ellipse = *all.layers[1];
  EXPECT_EQ(shapeOn(ellipse).kind(), Kind::Ellipse);
  EXPECT_EQ(shapeOn(ellipse).fill(), Fill::None);
  EXPECT_FLOAT_EQ(shapeOn(ellipse).lineWidth(), 6.0f);
  expectAt(ellipse.size(), 80.0f, 40.0f);

  const PhLayer &path = *all.layers[2];
  EXPECT_EQ(shapeOn(path).kind(), Kind::Path);
  const auto points = shapeOn(path).vectorShape().points();
  ASSERT_EQ(points.size(), 3u);
  expectAt(points[0], 0.0f, 1.0f);
  expectAt(points[2], 0.5f, 0.0f);
}

TEST(PhShapeLayers, AHoleIsAShapeOfItsOwnThatIsTakenAway) {
  // A ring, what is in its hole again, and one beside it.
  const auto all = made("<path fill-rule='evenodd' d='M10 10H60V60H10Z"
                        "M20 20H50V50H20ZM30 30H40V40H30ZM70 70H90V90H70Z'/>");
  ASSERT_EQ(all.layers.size(), 1u);
  const PhLayer &group = *all.layers[0];
  ASSERT_EQ(group.childCount(), 3u);
  const PhLayer &ring = *group.getChild(0);
  const auto *merge = ring.getComponent<PhShapeMergeLayerComponent>();
  ASSERT_TRUE(merge);
  EXPECT_EQ(merge->operation(),
            PhShapeMergeLayerComponent::Operation::Subtract);
  ASSERT_EQ(ring.childCount(), 1u);
  expectAt(ring.getChild(0)->size(), 60.0f, 60.0f);
  expectAt(ring.getChild(0)->position(), 0.0f, 0.0f);
  EXPECT_FALSE(group.getChild(1)->getComponent<PhShapeMergeLayerComponent>());
  expectAt(group.getChild(1)->size(), 20.0f, 20.0f);

  // Gone round the same way twice it is no hole, and nobody sees it.
  const auto same = made("<path d='M10 10H60V60H10ZM20 20H50V50H20Z'/>");
  ASSERT_EQ(same.layers.size(), 1u);
  EXPECT_EQ(same.layers[0]->childCount(), 0u);
  const auto other = made("<path d='M10 10H60V60H10ZM20 20V50H50V20Z'/>");
  ASSERT_EQ(other.layers.size(), 1u);
  EXPECT_EQ(other.layers[0]->childCount(), 1u);
}

TEST(PhShapeLayers, WhatIsOneAsAWholeIsAGroup) {
  auto all = made("<g id='Pair' opacity='.5'><rect width='50' height='50'/>"
                  "<rect x='50' width='50' height='50'/></g>");
  ASSERT_EQ(all.layers.size(), 1u);
  EXPECT_EQ(all.layers[0]->name(), "Pair");
  EXPECT_FLOAT_EQ(all.layers[0]->opacity(), 0.5f);
  EXPECT_TRUE(all.layers[0]->getComponent<PhGroupLayerComponent>());
  EXPECT_EQ(all.layers[0]->childCount(), 2u);
  expectAt(all.layers[0]->position(), 0.0f, 50.0f);
  expectAt(all.layers[0]->getChild(0)->position(), -50.0f, 0.0f);

  // One that says nothing is none.
  all = made("<g fill='red'><rect width='50' height='50'/>"
             "<rect x='50' width='50' height='50'/></g>");
  EXPECT_EQ(all.layers.size(), 2u);

  all = made("<clipPath id='c'><circle cx='50' cy='50' r='20'/></clipPath>"
             "<rect width='100' height='100' clip-path='url(#c)'/>");
  ASSERT_EQ(all.layers.size(), 1u);
  const auto *how = all.layers[0]->getComponent<PhGroupLayerComponent>();
  ASSERT_TRUE(how && how->matteLayer());
  EXPECT_EQ(how->matteMode(), PhGroupLayerComponent::MatteMode::Alpha);
  EXPECT_EQ(how->matteLayer()->name(), "Clip");
  EXPECT_EQ(shapeOn(*how->matteLayer()).kind(), Kind::Ellipse);

  all = made("<filter id='f'><feGaussianBlur stdDeviation='2'/></filter>"
             "<rect x='30' y='30' width='20' height='20' filter='url(#f)'/>");
  ASSERT_EQ(all.layers.size(), 1u);
  const auto *blur = all.layers[0]->getComponent<PhBlurLayerComponent>();
  ASSERT_TRUE(blur);
  EXPECT_FLOAT_EQ(blur->sigma(), 4.0f);
}

// A line that is stretched is that of a layer that is.
TEST(PhShapeLayers, AStretchedPenIsAStretchedLayer) {
  const auto all = made("<g transform='translate(50 50) rotate(-30) "
                        "scale(2 .5)'><circle r='10' stroke='red' "
                        "stroke-width='4'/></g>");
  ASSERT_EQ(all.layers.size(), 1u);
  const PhLayer &layer = *all.layers[0];
  EXPECT_NEAR(layer.scale().x() / layer.scale().y(), 4.0f, 0.01f);
  EXPECT_NEAR(std::fmod(layer.rotation() + 360.0f, 180.0f), 30.0f, 0.01f);
  EXPECT_NEAR(shapeOn(layer).lineWidth(), 8.0f, 0.01f);
  expectAt(layer.position(), 0.0f, 0.0f);
}

TEST(PhShapeLayers, SaysWhatIsAnother) {
  EXPECT_EQ(made("<path d='M0 0H90' stroke='red' stroke-dasharray='1 2 3 4'/>")
                .notes.size(),
            1u);
  EXPECT_TRUE(
      made("<path d='M0 0H90' stroke='red' stroke-dasharray='1 2 1 2'/>")
          .notes.empty());
  EXPECT_TRUE(made("").layers.empty());
  EXPECT_TRUE(made("<rect width='9' height='9' opacity='0'/>").layers.empty());
  std::string many;
  for (size_t i = 0; i <= PhShapeLayers::kMostLayers; ++i)
    many += "<rect width='9' height='9'/>";
  const auto all = made(many);
  EXPECT_TRUE(all.isTooMuch);
  EXPECT_TRUE(all.layers.empty());
}

TEST(PhShapeLayers, KeepsTheColoursOfItsLayer) {
  PhShapeLayers::How how;
  how.oneColor = PhColor(0.5f, 1.0f, 0.0f, 1.0f);
  how.tint = PhColor(1.0f, 0.5f, 1.0f, 1.0f);
  const auto all = made("<mask id='m'><rect width='50' height='100' "
                        "fill='white'/></mask><rect width='100' height='100' "
                        "fill='red' fill-opacity='.5' mask='url(#m)'/>",
                        how);
  ASSERT_EQ(all.layers.size(), 1u);
  const PhLayer &group = *all.layers[0];
  ASSERT_EQ(group.childCount(), 2u);
  EXPECT_EQ(shapeOn(*group.getChild(0)).fillColor(),
            PhColor(0.5f, 0.5f, 0.0f, 0.5f));
  EXPECT_EQ(shapeOn(*group.getChild(1)).fillColor(), PhColor::White)
      << "what masks is as light as it was";
}

// What moved its letters goes with the text, and comes back with it.
TEST(PhConvertToShapesCommand, ATextIsAShapeForEachLetter) {
  std::string path;
  for (const char *each : {"C:/Windows/Fonts/arial.ttf",
                           "/System/Library/Fonts/Supplemental/Arial.ttf",
                           "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                           "/usr/share/fonts/TTF/DejaVuSans.ttf",
                           "/usr/share/fonts/dejavu/DejaVuSans.ttf"})
    if (path.empty() && std::filesystem::exists(each))
      path = each;
  if (path.empty())
    GTEST_SKIP() << "no TrueType font available on host";
  PhSceneComposite scene;
  PhLayer *layer = scene.rootLayer()->createChild("Title");
  auto text = std::make_shared<PhTextLayerComponent>();
  layer->addComponent(text);
  layer->addComponent(std::make_shared<PhRendererLayerComponent>());
  EXPECT_TRUE(PhConvertToShapesCommand::isFor(*layer));
  EXPECT_FALSE(PhConvertToShapesCommand(layer).whyNot().empty())
      << "nothing written";
  text->setText("lo B");
  auto font = std::make_shared<PhFileFontResource>();
  font->setSourcePath(path);
  text->setFont(PhRef<PhFontResource>(font));
  text->setFontSize(100);
  text->setColor(PhColor(1.0f, 0.5f, 0.0f, 1.0f));
  // One whose letters are yet to come is as it is written.
  auto animator = std::make_shared<PhTextAnimatorLayerComponent>();
  animator->setOpacity(0.0f);
  layer->addComponent(animator);
  text->onUpdateContent();
  const PhVector2f size = layer->size();

  PhConvertToShapesCommand convert(layer);
  EXPECT_EQ(convert.whyNot(), "");
  const auto before = layer->nodeComponents();
  convert.execute();
  ASSERT_EQ(layer->childCount(), 3u) << "a space is nothing";
  EXPECT_TRUE(layer->nodeComponents().empty());
  EXPECT_EQ(layer->size(), size);
  const PhLayer &l = *layer->getChild(0), &o = *layer->getChild(1),
                &b = *layer->getChild(2);
  EXPECT_EQ(l.name(), "l");
  EXPECT_EQ(shapeOn(l).kind(), Kind::Rectangle);
  EXPECT_EQ(shapeOn(l).fillColor(), PhColor(1.0f, 0.5f, 0.0f, 1.0f));
  EXPECT_EQ(o.childCount(), 1u) << "a hole";
  EXPECT_EQ(b.childCount(), 2u);
  EXPECT_LT(shapeOn(o).vectorShape().pointCount(), 40u) << "curves stay curves";
  EXPECT_LT(l.position().x(), o.position().x());
  EXPECT_LT(o.position().x(), b.position().x());
  convert.undo();
  EXPECT_EQ(layer->childCount(), 0u);
  EXPECT_EQ(layer->nodeComponents(), before);
}

TEST(PhConvertToShapesCommand, PutsThemUnderTheLayerAndTakesThemBack) {
  PhSceneComposite scene;
  PhLayer *layer = scene.rootLayer()->createChild("Icon");
  layer->setSize({200.0f, 200.0f});
  EXPECT_FALSE(PhConvertToShapesCommand::isFor(*layer));
  EXPECT_FALSE(PhConvertToShapesCommand(layer).whyNot().empty());

  const auto file =
      std::filesystem::temp_directory_path() / "PhShapeLayersTest.svg";
  std::ofstream(file) << svgOf("<rect width='50' height='50'/>"
                               "<circle cx='50' cy='50' r='20'/>");
  auto picture = std::make_shared<PhSvgResource>();
  picture->loadSource(file.string());
  layer->addComponent(std::make_shared<PhBlurLayerComponent>());
  auto svg = std::make_shared<PhSvgLayerComponent>();
  layer->addComponent(svg);
  auto renderer = std::make_shared<PhRendererLayerComponent>();
  renderer->setBlendMode(PhBlendMode2d::Additive);
  layer->addComponent(renderer);
  PhLayer *there = layer->createChild("There");
  EXPECT_TRUE(PhConvertToShapesCommand::isFor(*layer));
  EXPECT_FALSE(PhConvertToShapesCommand(layer).whyNot().empty()) << "none yet";
  svg->setPicture(PhRef<PhSvgResource>(picture));
  picture->load();
  std::filesystem::remove(file);

  PhConvertToShapesCommand convert(layer);
  EXPECT_EQ(convert.whyNot(), "");
  const auto before = layer->nodeComponents();
  for (int i = 0; i < 2; ++i) {
    convert.execute();
    ASSERT_EQ(layer->childCount(), 3u);
    EXPECT_EQ(layer->getChild(0)->name(), "Rectangle");
    EXPECT_EQ(layer->getChild(1)->name(), "Ellipse");
    EXPECT_EQ(layer->getChild(2), there) << "over them, as it was";
    EXPECT_FALSE(layer->getComponent<PhSvgLayerComponent>());
    EXPECT_FALSE(layer->getComponent<PhRendererLayerComponent>());
    EXPECT_TRUE(layer->getComponent<PhBlurLayerComponent>());
    const auto *group = layer->getComponent<PhGroupLayerComponent>();
    ASSERT_TRUE(group);
    EXPECT_EQ(group->blendMode(), PhGroupLayerComponent::BlendMode::Add);
    convert.undo();
    ASSERT_EQ(layer->childCount(), 1u);
    EXPECT_EQ(layer->nodeComponents(), before);
  }
}
