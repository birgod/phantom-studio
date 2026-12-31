#include "timeline/PhShineMotions.hpp"

#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhTextLayerComponent.hpp>

#include <cmath>
#include <memory>

#include <gtest/gtest.h>

using PhShineMotions::shineFor;

TEST(PhShineMotions, GoesTheSameWayAsItIsSeen) {
  PhSceneComposite scene;
  PhLayer *canvas = scene.createLayer("Canvas");
  canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());
  canvas->setRotation(90.0f);
  PhLayer *layer = canvas->createChild("Layer");
  const auto angle = [&] {
    return std::remainder(shineFor(*layer)->angle(), 360.0f);
  };
  EXPECT_NEAR(angle(), -20.0f, 1e-3f);
  EXPECT_FALSE(shineFor(*layer)->shines()) << "not yet";
  layer->setRotation(50.0f);
  EXPECT_NEAR(angle(), -70.0f, 1e-3f);
  layer->setRotation(0.0f);
  layer->setScale({-1.0f, 1.0f});
  EXPECT_NEAR(angle(), -160.0f, 1e-3f) << "mirrored";
  // Drawn twice as wide, a band leans twice as much: in the layer it leans
  // less.
  layer->setScale({2.0f, 1.0f});
  EXPECT_NEAR(std::tan(angle() * 3.14159265f / 180.0f),
              std::tan(-20.0f * 3.14159265f / 180.0f) / 2.0f, 1e-4f);
  layer->setScale({0.0f, 0.0f});
  EXPECT_NEAR(angle(), -20.0f, 1e-3f) << "popping in";
}

// Light on white is not seen: what is around it is darker then.
TEST(PhShineMotions, WhatIsWhiteIsDarkerBesideIt) {
  PhSceneComposite scene;
  PhLayer *group = scene.createLayer("Canvas")->createChild("Group");
  PhLayer *title = group->createChild("Title");
  auto text = std::make_shared<PhTextLayerComponent>();
  auto renderer = std::make_shared<PhRendererLayerComponent>();
  title->addComponent(text);
  title->addComponent(renderer);
  text->setColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  EXPECT_GT(shineFor(*title)->dim(), 0.2f);
  EXPECT_GT(shineFor(*group)->dim(), 0.2f) << "by what is in it";
  renderer->setTint(PhColor(0.5f, 0.5f, 0.5f, 1.0f));
  EXPECT_FLOAT_EQ(shineFor(*title)->dim(), 0.0f);
  renderer->setTint(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  text->setColor(PhColor(0.9f, 0.2f, 0.2f, 1.0f));
  EXPECT_FLOAT_EQ(shineFor(*title)->dim(), 0.0f);
  text->setColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  text->setFill(PhTextLayerComponent::Fill::None);
  EXPECT_FLOAT_EQ(shineFor(*title)->dim(), 0.0f);
  text->setFill(PhTextLayerComponent::Fill::Linear);
  EXPECT_FLOAT_EQ(shineFor(*title)->dim(), 0.0f) << "which may be any";
  text->setFill(PhTextLayerComponent::Fill::Solid);
  // Of a picture that is not known.
  group->createChild("Photo")->addComponent(
      std::make_shared<PhRendererLayerComponent>());
  EXPECT_FLOAT_EQ(shineFor(*group)->dim(), 0.0f);
}
