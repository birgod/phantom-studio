#include <font/PhFontSystem.hpp>
#include <resource/font/PhFileFontResource.hpp>
#include <scene/PhPointerRouting.hpp>
#include <scene/PhSceneNodeArchive.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhFaderLayerComponents.hpp>
#include <scene/composite/components/PhLayoutLayerComponent.hpp>
#include <scene/composite/components/PhSwitcherLayerComponent.hpp>
#include <scene/composite/components/PhTextLayerComponent.hpp>
#include <scene/composite/components/PhTransformGizmoLayerComponent.hpp>
#include <serialization/PhArchive.hpp>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// A layout decides where its layer's children are, over what they are of their
// own: that is saved, and is there again when the layout is gone.
namespace {

// A layout of 400 x 200 with no room around it or between.
struct Laid {
  PhSceneComposite scene;
  PhLayer *node = nullptr;
  PhLayoutLayerComponent *layout = nullptr;

  explicit Laid(PhLayoutDirection direction = PhLayoutDirection::Row) {
    node = scene.rootLayer()->createChild("Layout");
    node->setSize({400.0f, 200.0f});
    layout = put(*node, direction);
    scene.load();
  }
  static PhLayoutLayerComponent *put(PhLayer &node,
                                     PhLayoutDirection direction) {
    auto component = std::make_shared<PhLayoutLayerComponent>();
    auto *made = component.get();
    made->setDirection(direction);
    made->setSpacing({0.0f, 0.0f});
    made->setPadding({0.0f, 0.0f});
    node.addComponent(std::move(component));
    return made;
  }
  PhLayer *add(float width = 40.0f, float height = 20.0f) {
    auto *child =
        node->createChild("Child" + std::to_string(node->childCount()));
    child->setSize({width, height});
    child->setPosition({7.0f, 9.0f});
    return child;
  }
  static PhLayoutItemLayerComponent *item(PhLayer &child) {
    auto component = std::make_shared<PhLayoutItemLayerComponent>();
    auto *made = component.get();
    child.addComponent(std::move(component));
    return made;
  }
};

// Where it is on its parent, from that one's top-left, y down.
PhRectf placeOf(const PhLayer &layer) {
  const PhLayer &parent = *layer.parent();
  const PhVector2f &size = layer.size();
  const float left = layer.position().x() - layer.pivot().x() * size.x() +
                     parent.pivot().x() * parent.size().x();
  const float top = (1.0f - parent.pivot().y()) * parent.size().y() -
                    layer.position().y() -
                    (1.0f - layer.pivot().y()) * size.y();
  return {left, top, size.x(), size.y()};
}

::testing::AssertionResult isAt(const PhLayer *layer, float x, float y, float w,
                                float h) {
  const PhRectf at = placeOf(*layer);
  if (std::abs(at.x() - x) < 0.01f && std::abs(at.y() - y) < 0.01f &&
      std::abs(at.width() - w) < 0.01f && std::abs(at.height() - h) < 0.01f)
    return ::testing::AssertionSuccess();
  return ::testing::AssertionFailure() << at.x() << ", " << at.y() << ", "
                                       << at.width() << " x " << at.height();
}

} // namespace

TEST(PhLayoutLayer, ARowSharesTheWidth) {
  Laid f;
  auto *a = f.add();
  auto *b = f.add();
  f.scene.updateContent();
  EXPECT_TRUE(isAt(a, 0, 0, 200, 200));
  EXPECT_TRUE(isAt(b, 200, 0, 200, 200));

  f.layout->setSpacing({10.0f, 99.0f});
  f.layout->setPadding({20.0f, 5.0f});
  f.scene.updateContent();
  EXPECT_TRUE(isAt(a, 20, 5, 175, 190));
  EXPECT_TRUE(isAt(b, 205, 5, 175, 190));
}

// In the outliner's order, whatever each one's pivot.
TEST(PhLayoutLayer, AColumnGoesDownInOrder) {
  Laid f(PhLayoutDirection::Column);
  auto *a = f.add();
  auto *b = f.add();
  b->setPivot({0.0f, 1.0f});
  f.node->setPivot({0.2f, 0.9f});
  f.scene.updateContent();
  EXPECT_TRUE(isAt(a, 0, 0, 400, 100));
  EXPECT_TRUE(isAt(b, 0, 100, 400, 100));
  b->moveTo(*f.node, 0);
  f.scene.updateContent();
  EXPECT_TRUE(isAt(b, 0, 0, 400, 100));
  EXPECT_TRUE(isAt(a, 0, 100, 400, 100));
}

TEST(PhLayoutLayer, AGridFillsRowByRow) {
  Laid f(PhLayoutDirection::Grid);
  std::vector<PhLayer *> all;
  for (int i = 0; i < 5; ++i)
    all.push_back(f.add());
  f.scene.updateContent();
  // Three across by itself, and the last row not full.
  const float third = 400.0f / 3.0f;
  EXPECT_TRUE(isAt(all[0], 0, 0, third, 100));
  EXPECT_TRUE(isAt(all[2], third * 2, 0, third, 100));
  EXPECT_TRUE(isAt(all[4], third, 100, third, 100));
  f.layout->setColumns(8);
  f.scene.updateContent();
  EXPECT_TRUE(isAt(all[4], 200, 0, 50, 200)) << "the empty ones are as wide";

  // Each its own size: a column is as wide as its widest.
  f.layout->setColumns(2);
  f.layout->setFill(false);
  f.layout->setAlign(PhLayoutAlign::Center);
  all[2]->setSize({100.0f, 50.0f});
  f.scene.updateContent();
  EXPECT_TRUE(isAt(all[0], 30, 0, 40, 20));
  EXPECT_TRUE(isAt(all[1], 100, 0, 40, 20));
  EXPECT_TRUE(isAt(all[2], 0, 20, 100, 50));
  EXPECT_TRUE(isAt(all[3], 100, 35, 40, 20));
}

TEST(PhLayoutLayer, EachItsOwnSizeWithTheRoomLeftPutSomewhere) {
  Laid f;
  f.layout->setFill(false);
  f.layout->setAlign(PhLayoutAlign::End);
  auto *a = f.add(100, 50);
  auto *b = f.add(60, 200);
  f.scene.updateContent();
  EXPECT_TRUE(isAt(a, 0, 150, 100, 50));
  EXPECT_TRUE(isAt(b, 100, 0, 60, 200));
  f.layout->setPack(PhLayoutPack::Center);
  f.scene.updateContent();
  EXPECT_TRUE(isAt(a, 120, 150, 100, 50));
  f.layout->setPack(PhLayoutPack::End);
  f.scene.updateContent();
  EXPECT_TRUE(isAt(b, 340, 0, 60, 200));
  f.layout->setPack(PhLayoutPack::SpaceBetween);
  f.scene.updateContent();
  EXPECT_TRUE(isAt(a, 0, 150, 100, 50));
  EXPECT_TRUE(isAt(b, 340, 0, 60, 200));

  // Too large for it: past the end, not over each other.
  a->setSize({500.0f, 50.0f});
  f.scene.updateContent();
  EXPECT_TRUE(isAt(a, 0, 150, 500, 50));
  EXPECT_TRUE(isAt(b, 500, 0, 60, 200));
}

TEST(PhLayoutLayer, AnItemSaysWhatItTakes) {
  Laid f;
  auto *a = f.add(100, 20);
  auto *b = f.add();
  auto *c = f.add();
  auto *background = f.add(33, 44);
  Laid::item(*a)->setShare(0.0f);
  Laid::item(*b)->setShare(2.0f);
  auto *out = Laid::item(*background);
  out->setLeftOut(true);
  f.scene.updateContent();
  EXPECT_TRUE(isAt(a, 0, 0, 100, 200));
  EXPECT_TRUE(isAt(b, 100, 0, 200, 200));
  EXPECT_TRUE(isAt(c, 300, 0, 100, 200));
  EXPECT_FALSE(background->isPlaced());
  EXPECT_EQ(background->position(), PhVector2f(7.0f, 9.0f));
  out->setEnabled(false);
  f.scene.updateContent();
  EXPECT_TRUE(background->isPlaced());
  out->setEnabled(true);
  f.scene.updateContent();
  EXPECT_EQ(background->size(), PhVector2f(33.0f, 44.0f));
}

TEST(PhLayoutLayer, WhatIsNotShownTakesNoRoom) {
  Laid f;
  auto *a = f.add();
  auto *b = f.add();
  a->setActive(false);
  f.scene.updateContent();
  EXPECT_TRUE(isAt(b, 0, 0, 400, 200));
  a->setActive(true);
  f.scene.updateContent();
  EXPECT_TRUE(isAt(b, 200, 0, 200, 200));

  // The one a switcher shows has it all.
  auto switcher = std::make_shared<PhSwitcherLayerComponent>();
  switcher->setTransition(PhTransition::Cut);
  switcher->setIndex(1);
  f.node->addComponent(switcher);
  f.scene.updateContent();
  EXPECT_TRUE(isAt(b, 0, 0, 400, 200));
}

// A panel is rows in a column: placed in one step, however deep.
TEST(PhLayoutLayer, LayoutsNestWithinAStep) {
  Laid f(PhLayoutDirection::Column);
  auto *row = f.add();
  f.add();
  Laid::put(*row, PhLayoutDirection::Row);
  auto *left = row->createChild("Left");
  auto *right = row->createChild("Right");
  f.scene.updateContent();
  EXPECT_TRUE(isAt(row, 0, 0, 400, 100));
  EXPECT_TRUE(isAt(left, 0, 0, 200, 100));
  EXPECT_TRUE(isAt(right, 200, 0, 200, 100));
  EXPECT_FALSE(f.scene.hasLiveContent());
}

// ── What a layer is of its own ──────────────────────────────────────────────

TEST(PhLayoutLayer, ALayerIsWhereItWasOnceNothingPlacesIt) {
  Laid f;
  auto *a = f.add();
  auto *b = f.add();
  const auto own = [](const PhLayer *layer) {
    return !layer->isPlaced() && layer->position() == PhVector2f(7.0f, 9.0f) &&
           layer->size() == PhVector2f(40.0f, 20.0f);
  };
  f.scene.updateContent();
  ASSERT_TRUE(a->isPlaced());
  f.layout->setEnabled(false);
  EXPECT_TRUE(own(a) && own(b));
  f.layout->setEnabled(true);
  f.scene.updateContent();
  ASSERT_TRUE(a->isPlaced());

  // Taken out of it.
  a->moveTo(*f.scene.rootLayer());
  EXPECT_TRUE(own(a));
  f.scene.updateContent();
  EXPECT_TRUE(own(a));
  EXPECT_TRUE(isAt(b, 0, 0, 400, 200));

  // Into another, which has it from then on.
  auto *other = f.scene.rootLayer()->createChild("Other");
  other->setSize({100.0f, 100.0f});
  Laid::put(*other, PhLayoutDirection::Row);
  b->moveTo(*other);
  f.scene.updateContent();
  EXPECT_TRUE(isAt(b, 0, 0, 100, 100));
  f.node->removeComponent(f.layout);
  EXPECT_TRUE(b->isPlaced());
  other->removeComponent(other->getComponent<PhLayoutLayerComponent>());
  EXPECT_TRUE(own(b));
}

TEST(PhLayoutLayer, WhatIsSavedIsItsOwn) {
  Laid f;
  auto *a = f.add();
  f.scene.updateContent();
  // Set while it is placed: its own changes, and nothing is seen of it.
  a->setPosition({1.0f, 2.0f});
  EXPECT_TRUE(isAt(a, 0, 0, 400, 200));
  const auto saved =
      PhSceneNodeArchive::saveNode(*a, PhSceneNodeArchive::resolver());
  const auto twin = std::make_unique<PhLayer>("Twin");
  twin->setPosition({1.0f, 2.0f});
  twin->setSize({40.0f, 20.0f});
  const auto expected =
      PhSceneNodeArchive::saveNode(*twin, PhSceneNodeArchive::resolver());
  for (const char *name : {"position", "size"}) {
    ASSERT_TRUE(saved.find(name));
    EXPECT_EQ(*saved.find(name), *expected.find(name)) << name;
  }
}

// An edit of one side takes the other as it was read, which is the layout's.
TEST(PhLayoutLayer, ASideItDecidesIsNoChoiceOfTheLayers) {
  Laid f;
  auto *a = f.add();
  Laid::item(*a)->setShare(0.0f);
  f.scene.updateContent();
  ASSERT_TRUE(isAt(a, 0, 0, 40, 200));
  a->setSize({90.0f, 200.0f});
  f.scene.updateContent();
  EXPECT_TRUE(isAt(a, 0, 0, 90, 200));
  EXPECT_EQ(a->ownSize(), PhVector2f(90.0f, 20.0f));
}

TEST(PhLayoutLayer, AnEditorCannotChangeWhatItDecides) {
  Laid f;
  auto *a = f.add();
  auto *item = Laid::item(*a);
  f.scene.updateContent();
  EXPECT_TRUE(a->isPropertyLocked("position"));
  EXPECT_TRUE(a->isPropertyLocked("position.x"));
  EXPECT_TRUE(a->isPropertyLocked("size"));
  EXPECT_TRUE(a->isPropertyLocked("size.y"));
  EXPECT_FALSE(a->isPropertyLocked("rotation"));
  EXPECT_FALSE(a->isPropertyLocked("name"));
  item->setShare(0.0f);
  f.scene.updateContent();
  EXPECT_FALSE(a->isPropertyLocked("size"));
  EXPECT_FALSE(a->isPropertyLocked("size.x"));
  EXPECT_TRUE(a->isPropertyLocked("size.y"));
  EXPECT_EQ(a->placedProperties(),
            (std::vector<std::string>{"position", "size.y"}));
  f.layout->setEnabled(false);
  EXPECT_FALSE(a->isPropertyLocked("position"));
}

// The frame around it does not drag it either.
TEST(PhLayoutLayer, AGizmoLeavesItWhereItIs) {
  Laid f;
  auto *a = f.add();
  auto gizmo = std::make_shared<PhTransformGizmoLayerComponent>();
  a->addComponent(gizmo);
  f.scene.setViewportSize(1000, 1000);
  f.scene.updateContent();
  const auto drag = [&] {
    const bool taken = gizmo->onEvent(PhMouseButtonEvent{
        PhMouseButtonEvent::Button::Left, PhMouseButtonEvent::Action::Press,
        505.0f, 505.0f, PhModNone});
    gizmo->onEvent(
        PhMouseMoveEvent{.x = 560.0f, .y = 520.0f, .dx = 0.0f, .dy = 0.0f});
    return taken;
  };
  EXPECT_FALSE(drag());
  EXPECT_EQ(a->ownPosition(), PhVector2f(7.0f, 9.0f));
  f.layout->setEnabled(false);
  EXPECT_TRUE(drag());
  EXPECT_NE(a->ownPosition(), PhVector2f(7.0f, 9.0f));
}

// ── What is on the layers ───────────────────────────────────────────────────

// A text is as large as its letters: in the middle of its share, and no larger
// for it.
TEST(PhLayoutLayer, ATextIsPlacedAndKeepsItsSize) {
  auto font = std::make_shared<PhFileFontResource>();
  font->setSourcePath(PhFontSystem::resolve("sans-serif"));
  if (!font->isFaceReady())
    GTEST_SKIP() << "no font on this machine";
  Laid f;
  auto *a = f.add();
  f.add();
  auto text = std::make_shared<PhTextLayerComponent>();
  text->setFont(PhRef<PhFontResource>(font));
  text->setFontSize(20);
  text->setText("Wide");
  a->addComponent(text);
  const PhVector2f size = text->contentSize();
  ASSERT_GT(size.x(), size.y());
  for (int step = 0; step < 3; ++step)
    f.scene.updateContent();
  EXPECT_EQ(text->fontSize(), 20);
  EXPECT_TRUE(
      isAt(a, 100 - size.x() / 2, 100 - size.y() / 2, size.x(), size.y()));
  f.layout->setAlign(PhLayoutAlign::Start);
  f.scene.updateContent();
  EXPECT_NEAR(placeOf(*a).y(), 0.0f, 0.01f);

  // Its own size is what a row of own sizes goes by, also once it changes.
  f.layout->setFill(false);
  text->setText("Much wider");
  f.scene.updateContent();
  EXPECT_NEAR(placeOf(*f.node->getChild(1)).x(), text->contentSize().x(),
              0.01f);
}

// What is pressed is what is seen.
TEST(PhLayoutLayer, APointerFindsAControlWhereItIsPlaced) {
  Laid f;
  f.node->addComponent(std::make_shared<PhCanvasLayerComponent>());
  f.add();
  auto *b = f.add();
  b->addComponent(std::make_shared<PhSliderLayerComponent>());
  f.scene.updateContent();
  f.scene.publishPointerRoutes();
  const auto at = [&](float x, float y) {
    const auto route =
        PhPointerRoutes::resolve(f.scene.id(), f.node->id(), x, y);
    return route ? route->layerId : std::string();
  };
  EXPECT_EQ(at(390, 190), b->id());
  EXPECT_EQ(at(210, 10), b->id());
  EXPECT_EQ(at(190, 100), "");
  PhPointerRoutes::forgetScene(f.scene.id());
}
