// The Computer Power node and the permission it needs, with a stand-in for the
// operating system: nothing here can switch this computer off.

#include <core/PhObjectMeta.hpp>
#include <graph/nodes/os/PhComputerPowerNode.hpp>
#include <os/PhSystemPower.hpp>
#include <scene/graph/PhGraphScene.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhGraphAssetsTest.hpp"

#include <mutex>
#include <vector>

namespace {

struct Asked {
  PhPowerAction action;
  bool force;
  bool operator==(const Asked &) const = default;
};

class PhComputerPowerNodeTest : public PhGraphAssetsTest {
protected:
  void SetUp() override {
    PhGraphAssetsTest::SetUp();
    // Before it is allowed.
    PhSystemPower::setBackend([this](PhPowerAction action, bool force) {
      const std::lock_guard lock(mutex);
      asked.push_back({action, force});
      return answer;
    });
    allow(true);
    node = add<PhComputerPowerNode>(scene);
    done = add<PhPulseCountNode>(scene);
    failed = add<PhPulseCountNode>(scene);
    wire(scene, node, "done", done, "in");
    wire(scene, node, "failed", failed, "in");
    scene.start();
    scene.update(0.1);
  }
  void TearDown() override {
    allow(false);
    scene.stop();
    // Ends what it was still asking.
    scene.graph().removeNode(node);
    PhSystemPower::setBackend({});
    PhGraphAssetsTest::TearDown();
  }

  static void allow(bool allowed) {
    PhSettingsServer::section<PhPowerSettings>()->allowPowerActions = allowed;
  }
  void pulse(const char *input) {
    node->findInput(input)->setValue(PhVariant(++pulses));
  }
  std::vector<Asked> requests() {
    const std::lock_guard lock(mutex);
    return asked;
  }
  static int countOf(const PhGraphNode *counter) {
    const PhVariant &count = counter->findOutput("count")->value();
    return count.isValid() ? static_cast<int>(count.toReal()) : 0;
  }
  // Steps the scene, no time passing in it, until the system has answered.
  bool answered() {
    const auto end =
        std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (countOf(done) + countOf(failed) == 0) {
      if (std::chrono::steady_clock::now() > end)
        return false;
      scene.update(0.0);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
  }
  bool pending() const { return node->findOutput("pending")->value().toBool(); }
  double remaining() const {
    return node->findOutput("remaining")->value().toReal();
  }

  std::mutex mutex;
  std::vector<Asked> asked;
  std::string answer;
  double pulses = 0.0;

  PhGraphScene scene;
  PhComputerPowerNode *node = nullptr;
  PhPulseCountNode *done = nullptr;
  PhPulseCountNode *failed = nullptr;
};

} // namespace

TEST(PhPowerSettings, OnlyThePersonAtTheComputerCanAllowIt) {
  EXPECT_FALSE(PhPowerSettings().allowPowerActions);
  PhTypeInfo *type = PhTypeRegistry::findType("PowerSettings");
  ASSERT_NE(type, nullptr);
  EXPECT_EQ(PhSettingsServer::scopeOf(type), PhSettingsScope::User);
  PhPropertyInfo *property = type->findProperty("allowPowerActions");
  ASSERT_NE(property, nullptr);
  EXPECT_TRUE(property->meta(PhMeta::LocalOnly));
}

TEST_F(PhComputerPowerNodeTest, AsksTheSystemWhenTheDelayIsOver) {
  node->setAction(PhPowerAction::Restart);
  node->setForce(true);
  node->setDelay(1.0);
  pulse("trigger");
  scene.update(0.1);
  EXPECT_TRUE(pending());
  scene.update(0.5);
  EXPECT_TRUE(pending());
  EXPECT_GT(remaining(), 0.0);
  EXPECT_LT(remaining(), 0.6);
  EXPECT_TRUE(requests().empty());

  scene.update(0.6);
  EXPECT_FALSE(pending());
  EXPECT_EQ(remaining(), 0.0);
  ASSERT_TRUE(answered());
  EXPECT_EQ(countOf(done), 1);
  EXPECT_EQ(countOf(failed), 0);
  EXPECT_EQ(requests(), (std::vector<Asked>{{PhPowerAction::Restart, true}}));
}

TEST_F(PhComputerPowerNodeTest, CancelKeepsTheComputerOn) {
  node->setDelay(1.0);
  pulse("trigger");
  scene.update(0.1);
  ASSERT_TRUE(pending());
  pulse("cancel");
  scene.update(0.1);
  EXPECT_FALSE(pending());
  scene.update(5.0);
  scene.update(5.0);
  EXPECT_TRUE(requests().empty());
  EXPECT_EQ(countOf(done), 0);
  EXPECT_EQ(countOf(failed), 0);

  // Both at once: it stays on.
  node->setDelay(0.0);
  pulse("trigger");
  pulse("cancel");
  scene.update(0.1);
  scene.update(0.1);
  EXPECT_FALSE(pending());
  EXPECT_TRUE(requests().empty());
}

TEST_F(PhComputerPowerNodeTest, StoppingTheSceneKeepsTheComputerOn) {
  node->setDelay(1.0);
  pulse("trigger");
  scene.update(0.1);
  ASSERT_TRUE(pending());
  scene.stop();
  scene.start();
  scene.update(0.1);
  // The trigger of before is not one of now.
  EXPECT_FALSE(pending());
  scene.update(5.0);
  scene.update(5.0);
  EXPECT_FALSE(pending());

  // The next one is, and the only one the system hears of.
  pulse("trigger");
  scene.update(0.1);
  EXPECT_TRUE(pending());
  scene.update(1.0);
  ASSERT_TRUE(answered());
  EXPECT_EQ(requests().size(), 1u);
}

TEST_F(PhComputerPowerNodeTest, ASecondTriggerDoesNotPutItOff) {
  node->setDelay(1.0);
  pulse("trigger");
  scene.update(0.1);
  scene.update(0.8);
  pulse("trigger");
  scene.update(0.1);
  scene.update(0.3);
  ASSERT_TRUE(answered());
  EXPECT_EQ(requests().size(), 1u);
}

TEST_F(PhComputerPowerNodeTest, SaysAtOnceThatItIsNotAllowed) {
  allow(false);
  node->setDelay(60.0);
  pulse("trigger");
  scene.update(0.1);
  scene.update(0.0);
  EXPECT_FALSE(pending());
  EXPECT_EQ(countOf(failed), 1);
  EXPECT_NE(node->failureMessage().find("Allow Power Actions"),
            std::string::npos);
  EXPECT_TRUE(requests().empty());
}

TEST_F(PhComputerPowerNodeTest, NotWhenItIsNoLongerAllowed) {
  node->setDelay(1.0);
  pulse("trigger");
  scene.update(0.1);
  ASSERT_TRUE(pending());
  allow(false);
  scene.update(1.0);
  ASSERT_TRUE(answered());
  EXPECT_EQ(countOf(failed), 1);
  EXPECT_TRUE(requests().empty());
}

TEST_F(PhComputerPowerNodeTest, SaysWhyTheSystemRefused) {
  answer = "somebody else is logged on";
  node->setAction(PhPowerAction::Sleep);
  node->setDelay(0.0);
  pulse("trigger");
  scene.update(0.1);
  ASSERT_TRUE(answered());
  EXPECT_EQ(countOf(failed), 1);
  EXPECT_EQ(countOf(done), 0);
  EXPECT_EQ(node->failureMessage(), answer);

  // And can be asked again.
  {
    const std::lock_guard lock(mutex);
    answer.clear();
  }
  pulse("trigger");
  scene.update(0.1);
  ASSERT_TRUE(eventually([&] {
    scene.update(0.0);
    return countOf(done) == 1;
  }));
  EXPECT_EQ(node->failureMessage(), "");
  EXPECT_EQ(requests(), (std::vector<Asked>{{PhPowerAction::Sleep, false},
                                            {PhPowerAction::Sleep, false}}));
}
