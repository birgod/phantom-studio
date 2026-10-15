#include <PhCommandServer.hpp>
#include <PhComponent2d.hpp>
#include <PhComponentClipboard.hpp>
#include <PhComponentValuesCommand.hpp>
#include <PhLightComponent3d.hpp>
#include <PhMoveComponentCommand.hpp>
#include <PhNode2d.hpp>
#include <PhNode3d.hpp>
#include <PhRemoveComponentCommand.hpp>
#include <PhScene2d.hpp>
#include <PhScene3d.hpp>
#include <PhSceneEdits.hpp>
#include <PhSwitcherComponent2d.hpp>
#include <gtest/gtest.h>
#include <memory>
#include <vector>

// What the property panel's component cards do -- reorder, reset, copy and
// paste, the enabled and lock switches -- checked on the engine side, where
// every one of them lands.
namespace {

struct Lights {
  PhScene3d scene;
  PhCommandServer commands;
  PhNode3d *node = scene.createNode("Lamp");
  std::vector<PhLightComponent3d *> lights;

  explicit Lights(int count = 3) {
    for (int i = 0; i < count; ++i) {
      auto light = std::make_shared<PhLightComponent3d>();
      light->setIntensity(static_cast<float>(i + 1));
      lights.push_back(light.get());
      node->addComponent(light);
    }
  }
  std::vector<float> order() const {
    std::vector<float> out;
    for (auto *c : node->getAllComponents())
      out.push_back(static_cast<PhLightComponent3d *>(c)->getIntensity());
    return out;
  }
};

class Probe2d : public PhComponent2d {
public:
  std::vector<bool> activity;
  void onActiveInHierarchyChanged(bool active) override {
    activity.push_back(active);
  }
};

} // namespace

TEST(PhComponentEditsTest, MovingReordersInOneStepAndUndoes) {
  Lights t;
  t.commands.execute(
      std::make_unique<PhMoveComponentCommand<PhNode3d>>(t.node, 0, 2));
  EXPECT_EQ(t.order(), (std::vector<float>{2, 3, 1}));
  EXPECT_EQ(t.node->getComponentIndex(t.lights[0]), 2u);
  EXPECT_EQ(t.lights[0]->getNode(), t.node) << "never detached";
  // The by-type lookup follows the node's order.
  EXPECT_EQ(t.node->getComponent<PhLightComponent3d>(), t.lights[1]);

  t.commands.undo();
  EXPECT_EQ(t.order(), (std::vector<float>{1, 2, 3}));
  EXPECT_EQ(t.node->getComponent<PhLightComponent3d>(), t.lights[0]);
}

TEST(PhComponentEditsTest, UndoingARemovalPutsItBackWhereItWas) {
  Lights t;
  t.commands.execute(
      std::make_unique<PhRemoveComponentCommand<PhNode3d>>(t.node, 1));
  EXPECT_EQ(t.order(), (std::vector<float>{1, 3}));
  t.commands.undo();
  EXPECT_EQ(t.order(), (std::vector<float>{1, 2, 3}));
}

TEST(PhComponentEditsTest, ResetGoesBackToANewOnesValuesButKeepsItsSwitches) {
  Lights t(1);
  auto *light = t.lights[0];
  const float fresh = PhLightComponent3d().getIntensity();
  light->setIntensity(fresh + 4.0f);
  light->setRange(123.0f);
  light->setEnabled(false);

  auto reset = std::make_unique<PhResetComponentCommand>(light);
  ASSERT_TRUE(reset->changesAnything());
  t.commands.execute(std::move(reset));
  EXPECT_FLOAT_EQ(light->getIntensity(), fresh);
  EXPECT_NE(light->getRange(), 123.0f);
  EXPECT_FALSE(light->isEnabled()) << "enabled is the card's own switch";

  t.commands.undo();
  EXPECT_FLOAT_EQ(light->getIntensity(), fresh + 4.0f);
  EXPECT_FLOAT_EQ(light->getRange(), 123.0f);

  // Nothing to say for one that is already new.
  PhLightComponent3d pristine;
  EXPECT_FALSE(PhResetComponentCommand(&pristine).changesAnything());
}

TEST(PhComponentEditsTest, ALockedComponentIsNotReset) {
  Lights t(1);
  t.lights[0]->setIntensity(42.0f);
  t.lights[0]->setLocked(true);
  EXPECT_FALSE(PhResetComponentCommand(t.lights[0]).changesAnything());
  t.lights[0]->setLocked(false);
  t.node->setLocked(true);
  EXPECT_FALSE(PhResetComponentCommand(t.lights[0]).changesAnything())
      << "nor one on a locked node";
}

TEST(PhComponentEditsTest, ValuesPasteOntoTheSameTypeOnly) {
  Lights from(1);
  Lights to(1);
  from.lights[0]->setIntensity(7.5f);
  from.lights[0]->setName("Key");
  const std::string copy = phCopyComponent(*from.lights[0]);
  ASSERT_FALSE(copy.empty());

  auto paste =
      std::make_unique<PhPasteComponentValuesCommand>(to.lights[0], copy);
  ASSERT_TRUE(paste->changesAnything());
  to.commands.execute(std::move(paste));
  EXPECT_FLOAT_EQ(to.lights[0]->getIntensity(), 7.5f);
  EXPECT_NE(to.lights[0]->getId(), from.lights[0]->getId());
  EXPECT_NE(to.lights[0]->getName(), "Key") << "its name is its own";
  to.commands.undo();
  EXPECT_FLOAT_EQ(to.lights[0]->getIntensity(), 1.0f);

  auto probe = std::make_shared<Probe2d>();
  EXPECT_FALSE(PhPasteComponentValuesCommand(probe.get(), copy)
                   .changesAnything());
}

TEST(PhComponentEditsTest, PastingAsNewMakesAnotherOne) {
  Lights from(1);
  from.lights[0]->setIntensity(9.0f);
  const std::string copy = phCopyComponent(*from.lights[0]);

  auto pasted = phPasteComponent3d(copy);
  auto *light = dynamic_cast<PhLightComponent3d *>(pasted.get());
  ASSERT_NE(light, nullptr);
  EXPECT_FLOAT_EQ(light->getIntensity(), 9.0f);
  EXPECT_NE(light->getId(), from.lights[0]->getId());
  EXPECT_EQ(phPasteComponent2d(copy), nullptr) << "a 3D copy is not a 2D one";
}

TEST(PhComponentEditsTest, AComponentCopyIsNotANodeCopy) {
  Lights t(1);
  const std::string component = phCopyComponent(*t.lights[0]);
  EXPECT_FALSE(phCanPasteSceneObjects(PhScene::SceneType::Scene3D, component));
  const std::vector<std::string> ids{t.node->getId()};
  EXPECT_FALSE(phReadCopiedComponent(phCopySceneObjects(t.scene, ids)));
}

TEST(PhComponentEditsTest, ADisabled2dComponentStopsTakingPart) {
  PhScene2d scene;
  PhNode2d *node = scene.getRootNode()->createChild("Node");
  auto first = std::make_shared<Probe2d>();
  auto second = std::make_shared<Probe2d>();
  node->addComponent(first);
  node->addComponent(second);
  EXPECT_EQ(node->getEnabledComponent<Probe2d>(), first.get());

  first->setEnabled(false);
  EXPECT_EQ(first->activity, (std::vector<bool>{false}))
      << "told, like a node going inactive";
  EXPECT_EQ(node->getEnabledComponent<Probe2d>(), second.get());

  node->setActive(false);
  first->setEnabled(true);
  EXPECT_EQ(first->activity, (std::vector<bool>{false}))
      << "still not taking part: its node is off";
  node->setActive(true);
  EXPECT_EQ(first->activity, (std::vector<bool>{false, true}));
}

TEST(PhComponentEditsTest, ADisabledSwitcherShowsEveryChild) {
  PhScene2d scene;
  PhNode2d *node = scene.getRootNode()->createChild("Switcher");
  auto switcher = std::make_shared<PhSwitcherComponent2d>();
  node->addComponent(switcher);
  PhNode2d *a = node->createChild("A");
  PhNode2d *b = node->createChild("B");
  switcher->setIndex(0);
  ASSERT_TRUE(a->isShown());
  ASSERT_FALSE(b->isShown());

  switcher->setEnabled(false);
  EXPECT_TRUE(b->isActiveInHierarchy());
  switcher->setEnabled(true);
  EXPECT_FALSE(b->isActiveInHierarchy());
}
