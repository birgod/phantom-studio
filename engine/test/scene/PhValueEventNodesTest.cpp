// The nodes that make a pulse of a value: When, as a condition starts and ends,
// and Changed, as a value becomes another one.

#include <core/PhColor.hpp>
#include <graph/nodes/flow/PhChangedNode.hpp>
#include <graph/nodes/flow/PhIfNode.hpp>
#include <graph/nodes/flow/PhWhenNode.hpp>
#include <graph/nodes/math/PhValueNode.hpp>
#include <math/PhQuaternion.hpp>
#include <math/PhVector.hpp>
#include <scene/graph/PhGraphScene.hpp>
#include "PhGraphAssetsTest.hpp"

#include <cmath>
#include <limits>
#include <map>
#include <vector>

namespace {

// Run by a pulse, gives a truth value and passes the pulse on.
class PhGiveTrueNode : public PhGraphNode {
public:
  PhGiveTrueNode() {
    setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
    addExecInput("in");
    addOutput("value", "bool");
    addExecOutput("out");
  }
  void process() override {
    findOutput("value")->setValue(true);
    trigger("out");
  }
};

int countOf(const PhGraphNode *counter) {
  const PhVariant &count = counter->findOutput("count")->value();
  return count.isValid() ? static_cast<int>(count.toReal()) : 0;
}

class PhWhenNodeTest : public PhGraphAssetsTest {
protected:
  void SetUp() override {
    PhGraphAssetsTest::SetUp();
    when = add<PhWhenNode>(scene);
    started = add<PhPulseCountNode>(scene);
    ended = add<PhPulseCountNode>(scene);
    wire(scene, when, "started", started, "in");
    wire(scene, when, "ended", ended, "in");
  }

  void step(PhVariant condition, double seconds = 0.1) {
    when->findInput("condition")->setValue(std::move(condition));
    scene.update(seconds);
  }
  bool active() const { return when->findOutput("active")->value().toBool(); }
  double progress() const {
    return when->findOutput("progress")->value().toReal();
  }

  PhGraphScene scene;
  PhWhenNode *when = nullptr;
  PhPulseCountNode *started = nullptr;
  PhPulseCountNode *ended = nullptr;
};

class PhChangedNodeTest : public PhGraphAssetsTest {
protected:
  void SetUp() override {
    PhGraphAssetsTest::SetUp();
    changed = add<PhChangedNode>(scene);
    counter = add<PhPulseCountNode>(scene);
    wire(scene, changed, "changed", counter, "in");
  }

  // How often it has fired after a step with `value`.
  int step(PhVariant value) {
    changed->findInput("value")->setValue(std::move(value));
    scene.update(0.1);
    return countOf(counter);
  }
  const PhVariant &out(const char *output) const {
    return changed->findOutput(output)->value();
  }

  PhGraphScene scene;
  PhChangedNode *changed = nullptr;
  PhPulseCountNode *counter = nullptr;
};

PhVariant vector(float x, float y, float z) {
  return PhVariant(std::make_shared<PhVector3f>(x, y, z));
}

} // namespace

TEST_F(PhWhenNodeTest, FiresAsItStartsAndAsItEnds) {
  scene.start();
  step(false);
  EXPECT_FALSE(active());
  step(true);
  EXPECT_TRUE(active());
  EXPECT_EQ(countOf(started), 1);
  step(true);
  step(true);
  EXPECT_EQ(countOf(started), 1) << "once, however long it holds";
  EXPECT_EQ(countOf(ended), 0);
  step(false);
  EXPECT_FALSE(active());
  EXPECT_EQ(countOf(ended), 1);
  step(true);
  EXPECT_EQ(countOf(started), 2);
  scene.stop();
}

TEST_F(PhWhenNodeTest, TakesANumberAsATruthValue) {
  scene.start();
  step(0.0);
  step(0.5);
  EXPECT_EQ(countOf(started), 1);
  step(2.0);
  EXPECT_EQ(countOf(started), 1);
  step(0.0);
  EXPECT_EQ(countOf(ended), 1);
  scene.stop();
}

TEST_F(PhWhenNodeTest, WhatHoldsAtTheStartIsNoChange) {
  when->findInput("condition")->setValue(true);
  scene.start();
  step(true);
  EXPECT_TRUE(active());
  EXPECT_DOUBLE_EQ(progress(), 1.0);
  EXPECT_EQ(countOf(started), 0);
  step(false);
  EXPECT_EQ(countOf(ended), 1);
  scene.stop();
}

TEST_F(PhWhenNodeTest, FiresAtTheStartWhenAsked) {
  when->setFireAtStart(true);
  when->findInput("condition")->setValue(true);
  scene.start();
  step(true);
  EXPECT_EQ(countOf(started), 1);
  scene.stop();

  // Each start anew.
  scene.start();
  step(true);
  EXPECT_EQ(countOf(started), 2);
  EXPECT_EQ(countOf(ended), 0);
  scene.stop();
}

// A sensor that has said nothing yet: its first word is a change.
TEST_F(PhWhenNodeTest, NoValueDoesNotHold) {
  scene.start();
  scene.update(0.1);
  EXPECT_FALSE(active());
  step(true);
  EXPECT_EQ(countOf(started), 1);
  scene.stop();
}

TEST_F(PhWhenNodeTest, HasToHoldForTheHoldTime) {
  when->setHoldTime(0.5);
  scene.start();
  step(false);
  step(true);
  EXPECT_DOUBLE_EQ(progress(), 0.0);
  step(true, 0.25);
  EXPECT_FALSE(active());
  EXPECT_DOUBLE_EQ(progress(), 0.5);

  // A break, and it begins again.
  step(false);
  EXPECT_DOUBLE_EQ(progress(), 0.0);
  EXPECT_FALSE(when->needsGraphTick());
  step(true);
  step(true, 0.25);
  EXPECT_EQ(countOf(started), 0);
  step(true, 0.25);
  EXPECT_TRUE(active());
  EXPECT_DOUBLE_EQ(progress(), 1.0);
  EXPECT_EQ(countOf(started), 1);
  EXPECT_FALSE(when->needsGraphTick()) << "nothing left to wait for";

  step(false);
  EXPECT_EQ(countOf(ended), 1) << "without a releaseTime, at once";
  scene.stop();
}

TEST_F(PhWhenNodeTest, HasToBeOverForTheReleaseTime) {
  when->setReleaseTime(0.5);
  scene.start();
  step(false);
  step(true);
  EXPECT_EQ(countOf(started), 1);
  step(false);
  step(false, 0.25);
  EXPECT_TRUE(active());
  EXPECT_DOUBLE_EQ(progress(), 0.5);
  step(true);
  EXPECT_DOUBLE_EQ(progress(), 1.0);
  EXPECT_EQ(countOf(started), 1) << "it never ended";
  step(false);
  step(false, 0.5);
  EXPECT_FALSE(active());
  EXPECT_DOUBLE_EQ(progress(), 0.0);
  EXPECT_EQ(countOf(ended), 1);
  scene.stop();
}

TEST_F(PhWhenNodeTest, TogglesEachTimeItStarts) {
  when->setToggle(true);
  scene.start();
  step(false);
  step(true);
  EXPECT_TRUE(active());
  EXPECT_EQ(countOf(started), 1);
  step(false);
  EXPECT_TRUE(active()) << "letting go does nothing";
  EXPECT_EQ(countOf(ended), 0);
  step(true);
  EXPECT_FALSE(active());
  EXPECT_EQ(countOf(ended), 1);
  step(false);
  step(true);
  EXPECT_TRUE(active());

  // No longer a toggle, it is what the condition is.
  step(false);
  when->setToggle(false);
  scene.update(0.1);
  EXPECT_FALSE(active());
  EXPECT_EQ(countOf(ended), 2);
  scene.stop();
}

// A pulse that runs a node reading `active` brings that up to date on the way:
// the pulse this makes goes out in the same step all the same.
TEST_F(PhWhenNodeTest, FiresWhenAPulseBringsItUpToDate) {
  auto *give = add<PhGiveTrueNode>(scene);
  auto *branch = add<PhIfNode>(scene);
  auto *yes = add<PhPulseCountNode>(scene);
  wire(scene, give, "value", when, "condition");
  wire(scene, give, "out", branch, "in");
  wire(scene, when, "active", branch, "condition");
  wire(scene, branch, "true", yes, "in");
  scene.start();
  scene.update(0.1);
  EXPECT_EQ(countOf(started), 0);
  scene.graph().processNode(give);
  EXPECT_EQ(countOf(yes), 1);
  EXPECT_EQ(countOf(started), 1);
  scene.update(0.1);
  EXPECT_EQ(countOf(started), 1);
  scene.stop();
}

TEST_F(PhChangedNodeTest, FiresForAnotherValue) {
  scene.start();
  EXPECT_EQ(step("intro"), 0) << "there from the start";
  EXPECT_EQ(out("value").toString(), "intro");
  EXPECT_EQ(step("intro"), 0);
  EXPECT_EQ(step("verse"), 1);
  EXPECT_EQ(out("value").toString(), "verse");
  EXPECT_EQ(out("previous").toString(), "intro");
  EXPECT_EQ(step("intro"), 2);
  scene.stop();
}

TEST_F(PhChangedNodeTest, TheFirstValueToComeIsAChange) {
  scene.start();
  scene.update(0.1);
  EXPECT_EQ(step(0.0), 1) << "0 is not nothing";
  EXPECT_FALSE(out("previous").isValid());
  scene.stop();

  // Started again, what is there is where it starts from.
  scene.start();
  scene.update(0.1);
  EXPECT_EQ(countOf(counter), 1);
  scene.stop();
}

TEST_F(PhChangedNodeTest, SmallMovesCountOnceTheyAddUp) {
  changed->setThreshold(0.25);
  scene.start();
  step(1.0);
  EXPECT_EQ(step(1.125), 0);
  EXPECT_EQ(step(1.25), 0) << "just the threshold is not more than it";
  EXPECT_DOUBLE_EQ(out("value").toReal(), 1.0);
  EXPECT_EQ(step(1.375), 1);
  EXPECT_DOUBLE_EQ(out("value").toReal(), 1.375);
  EXPECT_DOUBLE_EQ(out("previous").toReal(), 1.0);
  scene.stop();
}

TEST_F(PhChangedNodeTest, ComparesWhatIsInAValue) {
  scene.start();
  step(vector(1, 2, 3));
  EXPECT_EQ(step(vector(1, 2, 3)), 0) << "made anew with the same numbers";
  EXPECT_EQ(step(vector(1, 2, 4)), 1);

  EXPECT_EQ(step(PhVariant(std::make_shared<PhColor>(1.f, 0.f, 0.f, 1.f))), 2);
  EXPECT_EQ(step(PhVariant(std::make_shared<PhColor>(1.f, 0.f, 0.f, 1.f))), 2);

  const auto turned = [](float w) {
    return PhVariant(std::make_shared<PhQuaternionf>(w, 0.f, 0.f, 0.5f));
  };
  EXPECT_EQ(step(turned(0.75f)), 3);
  EXPECT_EQ(step(turned(0.75f)), 3);
  EXPECT_EQ(step(turned(0.25f)), 4);

  using Object = std::map<std::string, PhVariant>;
  const auto zone = [](const char *name) {
    return PhVariant(
        std::make_shared<Object>(Object{{"zone", PhVariant(name)}}));
  };
  EXPECT_EQ(step(zone("a")), 5);
  EXPECT_EQ(step(zone("a")), 5);
  EXPECT_EQ(step(zone("b")), 6);

  EXPECT_EQ(step("1"), 7);
  EXPECT_EQ(step(1.0), 8) << "text is not a number";
  scene.stop();
}

// A division gone wrong says so once, not every frame.
TEST_F(PhChangedNodeTest, NotANumberIsOneValue) {
  scene.start();
  step(1.0);
  EXPECT_EQ(step(std::nan("")), 1);
  EXPECT_EQ(step(std::nan("")), 1);
  const double endless = std::numeric_limits<double>::infinity();
  EXPECT_EQ(step(endless), 2);
  EXPECT_EQ(step(endless), 2);
  EXPECT_EQ(step(1.0), 3);
  scene.stop();
}

TEST_F(PhChangedNodeTest, FollowsAWire) {
  auto *number = add<PhValueNode>(scene);
  wire(scene, number, number->outputs()[0]->name().c_str(), changed, "value");
  number->setValue(1.0);
  scene.start();
  scene.update(0.1);
  EXPECT_EQ(countOf(counter), 0);
  number->setValue(2.0);
  scene.update(0.1);
  scene.update(0.1);
  EXPECT_EQ(countOf(counter), 1);
  scene.stop();
}
