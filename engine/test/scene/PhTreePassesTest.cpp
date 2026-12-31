#include <PhEngine.hpp>
#include <scene/2d/PhNode2d.hpp>
#include <scene/2d/PhScene2d.hpp>
#include <scene/2d/components/PhSpriteComponent2d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhAudioSourceComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhModelComponent3d.hpp>
#include <scene/3d/components/PhPointCloudRendererComponent3d.hpp>
#include <scene/PhTreeChanges.hpp>

#include <functional>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// A step goes by a list of what does something, and comes to the same as going
// through the whole tree does.
namespace {

std::vector<std::string> acted;

struct Acting3d : PhComponent3d {
  std::function<void()> once;
  void onUpdate(double) override {
    acted.push_back(id());
    if (const auto act = std::exchange(once, nullptr))
      act();
  }
};
struct ActingNode3d : PhNode3d {
  void onUpdate(double) override { acted.push_back(id()); }
};
struct Living2d : PhComponent2d {
  bool isLive = false;
  void onUpdateContent() override { acted.push_back(id()); }
  bool hasLiveContent() const override { return isLive; }
};

class PhTreePassesTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    PhEngineConfig config;
    config.display = PhEngineDisplay::Off;
    config.gpu = PhEngineGpu::Off;
    ASSERT_TRUE(PhEngine::instance().initialize(config));
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override { acted.clear(); }

  static Acting3d &actOn(PhNode3d &node) {
    auto component = std::make_shared<Acting3d>();
    node.addComponent(component);
    return *component;
  }
  std::vector<std::string> step() {
    acted.clear();
    scene.update(0.1);
    return std::exchange(acted, {});
  }
  std::vector<std::string> walk() {
    acted.clear();
    scene.rootNode()->updateNode(0.1);
    return std::exchange(acted, {});
  }

  PhScene3d scene;
};

} // namespace

TEST_F(PhTreePassesTest, IsTheSameAsAWalk) {
  std::mt19937 numbers{3};
  const auto random = [&](size_t below) { return numbers() % below; };
  const auto all = [&] {
    std::vector<PhNode3d *> nodes{scene.rootNode()};
    for (PhObject *object : scene.collectObjects())
      if (auto *node = dynamic_cast<PhNode3d *>(object))
        nodes.push_back(node);
    return nodes;
  };
  scene.start();
  size_t most = 0;
  for (int round = 0; round < 800; ++round) {
    const std::vector<PhNode3d *> nodes = all();
    PhNode3d &node = *nodes[random(nodes.size())];
    const bool isRoot = &node == scene.rootNode();
    switch (random(9)) {
    case 0:
    case 1: {
      auto child = random(3) ? std::make_unique<PhNode3d>()
                             : std::make_unique<ActingNode3d>();
      node.insertChild(std::move(child), random(node.childCount() + 1));
      break;
    }
    case 2:
    case 3:
      actOn(node);
      break;
    case 4:
      node.addComponent(std::make_shared<PhMeshComponent3d>());
      break;
    case 5:
      node.setEnabled(random(4) > 0);
      break;
    case 6:
      node.setActive(random(4) > 0);
      break;
    case 7:
      if (node.componentCount() > 0) {
        PhComponent3d *component =
            node.getComponentAt(random(node.componentCount()));
        if (random(2))
          component->setEnabled(random(3) > 0);
        else
          node.removeComponent(component);
      }
      break;
    case 8:
      if (isRoot)
        break;
      if (random(3))
        node.moveTo(*nodes[random(nodes.size())], random(4));
      else if (nodes.size() > 40)
        scene.removeNodeSafe(&node);
      break;
    }
    if (random(5) == 0)
      scene.flushPendingDeletions();
    const std::vector<std::string> walked = walk();
    ASSERT_EQ(step(), walked) << "round " << round;
    ASSERT_EQ(step(), walked) << "again in round " << round;
    most = std::max(most, walked.size());
  }
  EXPECT_GT(most, 20u);
}

TEST_F(PhTreePassesTest, OnlyWhatDoesSomethingIsAsked) {
  using Pass = PhNode::Pass;
  EXPECT_FALSE(PhNode3d().answersTo(Pass::Update));
  EXPECT_FALSE(PhNode3d().answersTo(Pass::Content));
  EXPECT_FALSE(PhNode2d().answersTo(Pass::LiveContent));
  EXPECT_FALSE(PhMeshComponent3d().answersTo(Pass::Update));
  EXPECT_FALSE(PhModelComponent3d().answersTo(Pass::Update));
  EXPECT_TRUE(PhModelComponent3d().answersTo(Pass::Content));
  EXPECT_TRUE(PhAudioSourceComponent3d().answersTo(Pass::Update));
  EXPECT_TRUE(PhSpriteComponent2d().answersTo(Pass::LiveContent));
  EXPECT_TRUE(PhMeshRendererComponent3d().answersTo(Pass::Draw));
  EXPECT_TRUE(PhPointCloudRendererComponent3d().answersTo(Pass::Draw));
  EXPECT_FALSE(PhAudioSourceComponent3d().answersTo(Pass::Draw));
  EXPECT_FALSE(PhLightComponent3d().answersTo(Pass::Draw));
  EXPECT_TRUE(PhLightComponent3d().answersTo(Pass::Gizmo));
  EXPECT_FALSE(PhMeshRendererComponent3d().answersTo(Pass::Gizmo));
  // Of a class nobody registered, nothing is known.
  EXPECT_TRUE(Acting3d().answersTo(Pass::Draw));
  EXPECT_TRUE(Acting3d().answersTo(Pass::Gizmo));
  EXPECT_TRUE(Acting3d().answersTo(Pass::Update));
  EXPECT_TRUE(Acting3d().answersTo(Pass::Content));
}

TEST_F(PhTreePassesTest, WhatOneSwitchesOffHasNoTurnAnyMore) {
  Acting3d &first = actOn(*scene.createNode("First"));
  PhNode3d *off = scene.createNode("Off");
  actOn(*off->createChild("Under"));
  Acting3d &gone = actOn(*scene.createNode("Gone"));
  Acting3d &alone = actOn(*scene.createNode("Alone"));
  Acting3d &last = actOn(*scene.createNode("Last"));
  scene.start();
  EXPECT_EQ(step().size(), 5u);
  first.once = [&] {
    off->setEnabled(false);
    alone.setEnabled(false);
    // Gone for good, at once.
    (void)scene.rootNode()->takeChild(gone.node());
  };
  const std::string firstId = first.id(), lastId = last.id();
  EXPECT_EQ(step(), (std::vector{firstId, lastId}));
}

// One that did not run a step before has a turn as soon as it does, when that
// is still to come.
TEST_F(PhTreePassesTest, WhatOneSwitchesOnHasItsTurn) {
  PhNode3d *before = scene.createNode("Before");
  actOn(*before);
  before->setEnabled(false);
  Acting3d &first = actOn(*scene.createNode("First"));
  PhNode3d *off = scene.createNode("Off");
  Acting3d &under = actOn(*off->createChild("Under"));
  off->setActive(false);
  Acting3d &last = actOn(*scene.createNode("Last"));
  scene.start();
  const std::vector expected{first.id(), last.id()};
  EXPECT_EQ(step(), expected);
  EXPECT_EQ(step(), expected);
  first.once = [&] {
    before->setEnabled(true);
    off->setActive(true);
  };
  EXPECT_EQ(step(), (std::vector{first.id(), under.id(), last.id()}));
  EXPECT_EQ(step().size(), 4u);
  EXPECT_EQ(step(), walk());
  // The last of all, for one that comes after it in the tree.
  Acting3d &end = actOn(*scene.createNode("End"));
  end.setEnabled(false);
  EXPECT_EQ(step().size(), 4u);
  EXPECT_EQ(step().size(), 4u);
  last.once = [&] { end.setEnabled(true); };
  EXPECT_EQ(step().back(), end.id());
}

TEST_F(PhTreePassesTest, WhatComesHasItsTurnAfterTheRest) {
  Acting3d &first = actOn(*scene.createNode("First"));
  Acting3d &last = actOn(*scene.createNode("Last"));
  scene.start();
  std::vector<std::string> expected{first.id(), last.id()};
  std::string later;
  first.once = [&] {
    auto made = std::make_unique<PhNode3d>();
    Acting3d &came = actOn(*scene.rootNode()->insertChild(std::move(made), 0));
    expected.push_back(came.id());
    came.once = [&] { later = actOn(*scene.createNode("Later")).id(); };
    // Another place is no other object.
    last.node()->moveTo(*scene.rootNode(), 0);
  };
  EXPECT_EQ(step(), expected);
  ASSERT_FALSE(later.empty());
  EXPECT_EQ(step(), walk());
  EXPECT_EQ(step().back(), later);
}

// More at once than the scene keeps note of.
TEST_F(PhTreePassesTest, NoneHasTwoTurnsHoweverMuchComes) {
  Acting3d &first = actOn(*scene.createNode("First"));
  for (int i = 0; i < 10; ++i)
    actOn(*scene.createNode("N"));
  scene.start();
  first.once = [&] {
    PhNode3d *node = scene.createNode("Many");
    for (size_t i = 0; i <= PhTreeChanges::kKept; ++i)
      node->moveTo(*scene.rootNode(), i % 2);
    actOn(*node);
  };
  EXPECT_EQ(step().size(), 12u);
  EXPECT_EQ(step().size(), 12u);
}

TEST_F(PhTreePassesTest, ContentIsKeptIn2dToo) {
  PhScene2d flat;
  PhNode2d *node = flat.rootNode()->createChild("N");
  for (int i = 0; i < 3; ++i) {
    node->addComponent(std::make_shared<PhSpriteComponent2d>());
    node->createChild("Under");
  }
  auto living = std::make_shared<Living2d>();
  node->getChild(1)->addComponent(living);
  flat.updateContent();
  EXPECT_TRUE(acted.empty()) << "it is not loaded";
  flat.load();
  flat.updateContent();
  EXPECT_EQ(acted, std::vector{living->id()});
  EXPECT_FALSE(flat.hasLiveContent());
  living->isLive = true;
  EXPECT_TRUE(flat.hasLiveContent());
  node->setActive(false);
  EXPECT_FALSE(flat.hasLiveContent());
  flat.updateContent();
  EXPECT_EQ(acted.size(), 1u);
}
