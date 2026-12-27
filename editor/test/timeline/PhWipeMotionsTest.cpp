#include "timeline/PhWipeMotions.hpp"

#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>

#include <cmath>
#include <memory>
#include <set>
#include <string>
#include <utility>

#include <gtest/gtest.h>

namespace {

using PhWipeMotions::Kind;
using PhWipeMotions::Motion;
using PhWipeMotions::Wipe;

const Motion &motion(const char *id) {
  const Motion *found = PhWipeMotions::find(id);
  EXPECT_NE(found, nullptr) << id;
  return *found;
}

} // namespace

// Before one begins there is nothing of what comes in, and all of what goes.
TEST(PhWipeMotions, EachBeginsAsItsKindSays) {
  PhSceneComposite scene;
  PhLayer *layer = scene.createLayer("Layer");
  std::set<std::string> ids;
  for (const Motion &each : PhWipeMotions::all()) {
    SCOPED_TRACE(each.id);
    EXPECT_TRUE(ids.insert(each.id).second) << "twice";
    const auto wipe = PhWipeMotions::wipeFor(each, *layer);
    EXPECT_EQ(each.kind == Kind::In, wipe->leavesNothing());
    EXPECT_EQ(each.kind == Kind::Out, wipe->leavesAll());
    EXPECT_EQ(wipe->kind(), each.wipe);
  }
  EXPECT_EQ(PhWipeMotions::find("none"), nullptr);
}

// As it is seen: "from the left" is that also for one that is turned.
TEST(PhWipeMotions, OneGoesAsItIsSeenAlongTheSidesOfItsLayer) {
  PhSceneComposite scene;
  PhLayer *canvas = scene.createLayer("Canvas");
  canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());
  // How the canvas itself is shown is another matter.
  canvas->setRotation(90.0f);
  PhLayer *group = canvas->createChild("Group");
  PhLayer *layer = group->createChild("Layer");
  const auto angle = [&](const char *id) {
    const float is = PhWipeMotions::wipeFor(motion(id), *layer)->angle();
    return std::remainder(is, 360.0f);
  };
  EXPECT_FLOAT_EQ(angle("wipeInLeft"), 0.0f);
  EXPECT_FLOAT_EQ(angle("wipeInTop"), -90.0f);
  EXPECT_FLOAT_EQ(angle("wipeOutTop"), 90.0f);
  layer->setRotation(12.0f);
  EXPECT_FLOAT_EQ(angle("wipeInLeft"), 0.0f) << "not across it";
  group->setRotation(80.0f);
  EXPECT_FLOAT_EQ(angle("wipeInLeft"), -90.0f);
  EXPECT_FLOAT_EQ(std::abs(angle("wipeInTop")), 180.0f);
  group->setRotation(0.0f);
  group->setScale({-2.0f, 1.0f});
  EXPECT_FLOAT_EQ(std::abs(angle("wipeInLeft")), 180.0f) << "mirrored";
  EXPECT_FLOAT_EQ(angle("wipeInTop"), -90.0f);
  EXPECT_TRUE(PhWipeMotions::wipeFor(motion("wipeInClock"), *layer)->reverse());
  EXPECT_FALSE(PhWipeMotions::wipeFor(motion("wipeInLeft"), *layer)->reverse());
  // Popping in it has no size as yet.
  layer->setScale({0.0f, 0.0f});
  EXPECT_FLOAT_EQ(angle("wipeInLeft"), 0.0f);
}

TEST(PhWipeMotions, IsForLayersInACanvas) {
  PhSceneComposite scene;
  PhLayer *canvas = scene.createLayer("Canvas");
  auto shown = std::make_shared<PhCanvasLayerComponent>();
  canvas->addComponent(shown);
  PhLayer *layer = canvas->createChild("Layer");
  auto wipe = std::make_shared<Wipe>();
  layer->addComponent(wipe);
  EXPECT_EQ(PhWipeMotions::layerOf(*layer), layer);
  EXPECT_EQ(PhWipeMotions::layerOf(*wipe), layer);
  EXPECT_EQ(PhWipeMotions::layerOf(*canvas), nullptr);
  EXPECT_EQ(PhWipeMotions::layerOf(*shown), nullptr);
}
