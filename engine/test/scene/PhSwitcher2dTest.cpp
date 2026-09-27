#include <PhComponent2d.hpp>
#include <PhNode2d.hpp>
#include <PhPropertyEditSession.hpp>
#include <PhReflection.hpp>
#include <PhScene2d.hpp>
#include <PhSwitcherComponent2d.hpp>
#include <gtest/gtest.h>
#include <memory>
#include <vector>

// A switcher decides which of its children take part in the scene. The
// rendering is checked on the GPU (PhSwitcherRenderTest); what is checked here
// is everything the picture depends on: which branch is active, what each
// branch's components are told, and when a transition lets go of the old one.
namespace {

// Records what a node's components are told.
class ProbeComponent2d : public PhComponent2d {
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
  PhScene2d scene;
  PhNode2d *switcherNode = nullptr;
  PhSwitcherComponent2d *switcher = nullptr;
  std::vector<PhNode2d *> choices;
  std::vector<ProbeComponent2d *> probes;

  explicit SwitcherFixture(int count = 3) {
    switcherNode = scene.getRootNode()->createChild("Switcher");
    auto component = std::make_shared<PhSwitcherComponent2d>();
    switcher = component.get();
    switcherNode->addComponent(std::move(component));
    for (int i = 0; i < count; ++i) {
      auto *child = switcherNode->createChild("Choice" + std::to_string(i));
      auto probe = std::make_shared<ProbeComponent2d>();
      probes.push_back(probe.get());
      child->addComponent(std::move(probe));
      choices.push_back(child);
    }
    scene.load();
  }
};

} // namespace

TEST(PhSwitcher2d, OnlyTheSelectedChildTakesPart) {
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

TEST(PhSwitcher2d, ComponentsAreToldWhenTheirBranchComesAndGoes) {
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

TEST(PhSwitcher2d, ContentBelowAHiddenBranchIsNotAdvanced) {
  SwitcherFixture f;
  f.scene.updateContent();
  EXPECT_EQ(f.probes[0]->contentUpdates, 1);
  EXPECT_EQ(f.probes[1]->contentUpdates, 0)
      << "a hidden movie taking frames is a hidden movie decoding";
}

TEST(PhSwitcher2d, ACrossfadeKeepsBothBranchesUntilItIsDone) {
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

TEST(PhSwitcher2d, ChangingMidwayLetsTheOldBranchGo) {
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

TEST(PhSwitcher2d, ACutAndAnUnloadedSwitcherChangeAtOnce) {
  SwitcherFixture f;
  f.switcher->setTransition(PhTransition::Cut);
  f.switcher->setIndex(1);
  EXPECT_FALSE(f.switcher->isTransitioning());

  // A value restored from a file has nothing to change from.
  PhScene2d scene;
  auto *node = scene.getRootNode()->createChild("Switcher");
  node->createChild("A");
  node->createChild("B");
  auto component = std::make_shared<PhSwitcherComponent2d>();
  auto *switcher = component.get();
  node->addComponent(std::move(component));
  switcher->setIndex(1);
  EXPECT_FALSE(switcher->isTransitioning());
  EXPECT_TRUE(node->getChild(1)->isActiveInHierarchy());
}

TEST(PhSwitcher2d, RestartOnSelectIsTheSwitchersChoice) {
  SwitcherFixture f;
  f.switcher->setTransition(PhTransition::Cut);
  f.switcher->setIndex(1);
  EXPECT_EQ(f.probes[1]->rewinds, 1);

  f.switcher->setRestartOnSelect(false);
  f.switcher->setIndex(0);
  EXPECT_EQ(f.probes[0]->rewinds, 0) << "carries on where it was";
}

TEST(PhSwitcher2d, ReorderingTheChildrenChangesWhatIsShown) {
  SwitcherFixture f;
  // Position is the index, so moving a child to the top shows it.
  f.switcherNode->insertChild(f.choices[2], 0);
  EXPECT_TRUE(f.choices[2]->isActiveInHierarchy());
  EXPECT_FALSE(f.choices[0]->isActiveInHierarchy());
}

// Not the switcher's doing: plain `active` reaches components the same way,
// which is what pauses a movie whose layer is switched off.
TEST(PhSwitcher2d, InactiveIsToldToComponentsWithoutASwitcher) {
  PhScene2d scene;
  auto *parent = scene.getRootNode()->createChild("Parent");
  auto *child = parent->createChild("Child");
  auto probe = std::make_shared<ProbeComponent2d>();
  auto *raw = probe.get();
  child->addComponent(std::move(probe));

  parent->setActive(false);
  EXPECT_EQ(raw->activity, std::vector<bool>{false});
  parent->setActive(true);
  EXPECT_EQ(raw->activity, (std::vector<bool>{false, true}));

  // A component arriving at an inactive node hears so at once.
  parent->setActive(false);
  auto late = std::make_shared<ProbeComponent2d>();
  auto *lateRaw = late.get();
  child->addComponent(std::move(late));
  EXPECT_EQ(lateRaw->activity, std::vector<bool>{false});
}

// What a graph sends it: a Value node's number, through Set Property.
TEST(PhSwitcher2d, AnIndexArrivesAsANumber) {
  SwitcherFixture f;
  f.switcher->setTransition(PhTransition::Cut);
  PhPropertyEditSession::applyDirect(f.switcher, "index", PhVariant(2.0));
  EXPECT_EQ(f.switcher->getIndex(), 2);
  EXPECT_TRUE(f.choices[2]->isActiveInHierarchy());
}
