#include <command/property/PhPropertyEditSession.hpp>
#include <reflection/PhReflection.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhLayerComponent.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhSwitcherLayerComponent.hpp>

#include <memory>
#include <vector>

#include <gtest/gtest.h>

// A switcher decides which of its children take part in the scene. The
// rendering is checked on the GPU (PhSwitcherRenderTest); what is checked here
// is everything the picture depends on: which branch is active, what each
// branch's components are told, and when a transition lets go of the old one.
namespace {

// Records what a node's components are told.
class ProbeLayerComponent : public PhLayerComponent {
public:
  std::vector<bool> activity;
  int rewinds = 0;
  int contentUpdates = 0;

  void onActiveInHierarchyChanged(bool active) override {
    activity.push_back(active);
  }
  void onRewind() override { ++rewinds; }
  void onUpdateContent() override { ++contentUpdates; }
};

struct SwitcherFixture {
  PhSceneComposite scene;
  PhLayer *switcherNode = nullptr;
  PhSwitcherLayerComponent *switcher = nullptr;
  std::vector<PhLayer *> choices;
  std::vector<ProbeLayerComponent *> probes;

  explicit SwitcherFixture(int count = 3) {
    switcherNode = scene.rootLayer()->createChild("Switcher");
    auto component = std::make_shared<PhSwitcherLayerComponent>();
    switcher = component.get();
    switcherNode->addComponent(std::move(component));
    for (int i = 0; i < count; ++i) {
      auto *child = switcherNode->createChild("Choice" + std::to_string(i));
      auto probe = std::make_shared<ProbeLayerComponent>();
      probes.push_back(probe.get());
      child->addComponent(std::move(probe));
      choices.push_back(child);
    }
    scene.load();
  }
};

} // namespace

TEST(PhSwitcherLayer, OnlyTheSelectedChildTakesPart) {
  SwitcherFixture f;
  EXPECT_TRUE(f.choices[0]->isActiveInHierarchy());
  EXPECT_FALSE(f.choices[1]->isActiveInHierarchy());
  EXPECT_FALSE(f.choices[2]->isActiveInHierarchy());

  f.switcher->setTransition(PhTransition::Cut);
  f.switcher->setIndex(2);
  EXPECT_FALSE(f.choices[0]->isActiveInHierarchy());
  EXPECT_TRUE(f.choices[2]->isActiveInHierarchy());
  // Their own `active` is not what changed: the switcher answers, it does not
  // rewrite authored state.
  EXPECT_TRUE(f.choices[0]->isActive());

  // Outside the children, nothing is shown -- a blackout.
  f.switcher->setIndex(-1);
  for (auto *choice : f.choices)
    EXPECT_FALSE(choice->isActiveInHierarchy());
}

TEST(PhSwitcherLayer, ComponentsAreToldWhenTheirBranchComesAndGoes) {
  SwitcherFixture f;
  // Choice 0 was never inactive, so it was never told anything; the others
  // were told once, when the switcher arrived.
  EXPECT_TRUE(f.probes[0]->activity.empty());
  EXPECT_EQ(f.probes[1]->activity, std::vector<bool>{false});

  f.switcher->setTransition(PhTransition::Cut);
  f.switcher->setIndex(1);
  EXPECT_EQ(f.probes[0]->activity, std::vector<bool>{false});
  EXPECT_EQ(f.probes[1]->activity, (std::vector<bool>{false, true}));
  EXPECT_EQ(f.probes[2]->activity, std::vector<bool>{false}); // not again
}

TEST(PhSwitcherLayer, ContentBelowAHiddenBranchIsNotAdvanced) {
  SwitcherFixture f;
  f.scene.updateContent();
  EXPECT_EQ(f.probes[0]->contentUpdates, 1);
  EXPECT_EQ(f.probes[1]->contentUpdates, 0)
      << "a hidden movie taking frames is a hidden movie decoding";
}

TEST(PhSwitcherLayer, ACrossfadeKeepsBothBranchesUntilItIsDone) {
  SwitcherFixture f;
  f.switcher->setTransition(PhTransition::Crossfade);
  f.switcher->setDuration(1.0);
  f.switcher->setIndex(1);

  ASSERT_TRUE(f.switcher->isTransitioning());
  EXPECT_TRUE(f.choices[0]->isActiveInHierarchy()) << "going out";
  EXPECT_TRUE(f.choices[1]->isActiveInHierarchy()) << "coming in";
  EXPECT_TRUE(f.switcher->drawsChildren());
  EXPECT_TRUE(f.scene.hasLiveContent()) << "the mix changes on its own";

  f.switcher->advance(0.5);
  EXPECT_TRUE(f.switcher->isTransitioning());
  EXPECT_NEAR(f.switcher->progress(), 0.5, 1e-9);

  f.switcher->advance(0.6);
  EXPECT_FALSE(f.switcher->isTransitioning());
  EXPECT_FALSE(f.choices[0]->isActiveInHierarchy());
  EXPECT_TRUE(f.choices[1]->isActiveInHierarchy());
  EXPECT_FALSE(f.switcher->drawsChildren());
  EXPECT_EQ(f.probes[0]->activity, std::vector<bool>{false});
}

TEST(PhSwitcherLayer, ATransitionRunsOnTheScenesTime) {
  SwitcherFixture f;
  f.switcher->setTransition(PhTransition::Crossfade);
  f.switcher->setDuration(1.0);
  f.switcher->setIndex(1);
  // The first step after the change shows it not begun.
  f.scene.advanceContent(50.0);
  EXPECT_EQ(f.switcher->progress(), 0.0);
  f.scene.advanceContent(50.25);
  EXPECT_NEAR(f.switcher->progress(), 0.25, 1e-9);
  f.scene.advanceContent(51.5);
  EXPECT_FALSE(f.switcher->isTransitioning());
}

TEST(PhSwitcherLayer, ChangingMidwayLetsTheOldBranchGo) {
  SwitcherFixture f;
  f.switcher->setDuration(1.0);
  f.switcher->setIndex(1);
  f.switcher->advance(0.3);
  f.switcher->setIndex(2);

  EXPECT_FALSE(f.choices[0]->isActiveInHierarchy());
  EXPECT_TRUE(f.choices[1]->isActiveInHierarchy()) << "now going out";
  EXPECT_TRUE(f.choices[2]->isActiveInHierarchy());
  EXPECT_NEAR(f.switcher->progress(), 0.0, 1e-9);
}

TEST(PhSwitcherLayer, ACutAndAnUnloadedSwitcherChangeAtOnce) {
  SwitcherFixture f;
  f.switcher->setTransition(PhTransition::Cut);
  f.switcher->setIndex(1);
  EXPECT_FALSE(f.switcher->isTransitioning());

  // A value restored from a file has nothing to change from.
  PhSceneComposite scene;
  auto *node = scene.rootLayer()->createChild("Switcher");
  node->createChild("A");
  node->createChild("B");
  auto component = std::make_shared<PhSwitcherLayerComponent>();
  auto *switcher = component.get();
  node->addComponent(std::move(component));
  switcher->setIndex(1);
  EXPECT_FALSE(switcher->isTransitioning());
  EXPECT_TRUE(node->getChild(1)->isActiveInHierarchy());
}

TEST(PhSwitcherLayer, RestartOnSelectIsTheSwitchersChoice) {
  SwitcherFixture f;
  f.switcher->setTransition(PhTransition::Cut);
  f.switcher->setIndex(1);
  EXPECT_EQ(f.probes[1]->rewinds, 1);

  f.switcher->setRestartOnSelect(false);
  f.switcher->setIndex(0);
  EXPECT_EQ(f.probes[0]->rewinds, 0) << "carries on where it was";
}

TEST(PhSwitcherLayer, AChildIsShownWithoutStartingOver) {
  SwitcherFixture f;
  f.switcher->setTransition(PhTransition::Cut);
  f.switcher->show(*f.choices[2]);
  EXPECT_EQ(f.switcher->index(), 2);
  EXPECT_TRUE(f.choices[2]->isActiveInHierarchy());
  EXPECT_EQ(f.probes[2]->rewinds, 0);
  EXPECT_TRUE(f.switcher->restartOnSelect());
  f.switcher->show(*f.switcherNode);
  EXPECT_EQ(f.switcher->index(), 2) << "no child of it";
}

TEST(PhSwitcherLayer, ReorderingTheChildrenChangesWhatIsShown) {
  SwitcherFixture f;
  // Position is the index, so moving a child to the top shows it.
  f.choices[2]->moveTo(*f.switcherNode, 0);
  EXPECT_TRUE(f.choices[2]->isActiveInHierarchy());
  EXPECT_FALSE(f.choices[0]->isActiveInHierarchy());
}

// Not the switcher's doing: plain `active` reaches components the same way,
// which is what pauses a movie whose layer is switched off.
TEST(PhSwitcherLayer, InactiveIsToldToComponentsWithoutASwitcher) {
  PhSceneComposite scene;
  auto *parent = scene.rootLayer()->createChild("Parent");
  auto *child = parent->createChild("Child");
  auto probe = std::make_shared<ProbeLayerComponent>();
  auto *raw = probe.get();
  child->addComponent(std::move(probe));

  parent->setActive(false);
  EXPECT_EQ(raw->activity, std::vector<bool>{false});
  parent->setActive(true);
  EXPECT_EQ(raw->activity, (std::vector<bool>{false, true}));

  // A component arriving at an inactive node hears so at once.
  parent->setActive(false);
  auto late = std::make_shared<ProbeLayerComponent>();
  auto *lateRaw = late.get();
  child->addComponent(std::move(late));
  EXPECT_EQ(lateRaw->activity, std::vector<bool>{false});
}

// What a graph sends it: a Value node's number, through Set Property.
TEST(PhSwitcherLayer, AnIndexArrivesAsANumber) {
  SwitcherFixture f;
  f.switcher->setTransition(PhTransition::Cut);
  PhPropertyEditSession::applyDirect(f.switcher, "index", PhVariant(2.0));
  EXPECT_EQ(f.switcher->index(), 2);
  EXPECT_TRUE(f.choices[2]->isActiveInHierarchy());
}
