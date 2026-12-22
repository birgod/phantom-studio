// Call Method: a method of an object of this graph, of another scene or of an
// asset, with its parameters as inputs.

#include <core/PhObjectMeta.hpp>
#include <graph/nodes/math/PhValueNode.hpp>
#include <resource/PhResource.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/graph/PhGraphScene.hpp>
#include <scene/graph/nodes/scene/PhCallMethodNode.hpp>
#include "PhGraphAssetsTest.hpp"

#include <numeric>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {

enum class PhCalledMood { Calm, Wild };

class PhCalledNode : public PhGraphNode {
public:
  PhCalledNode() { setName("Called"); }

  int add(int a, int b) { return last = a + b; }
  std::string greet(const std::string &who, bool loud) {
    return who + (loud ? "!" : ".");
  }
  PhCalledMood changeMood(PhCalledMood mood) { return mood_ = mood; }
  PhGraphNode *follow(PhGraphNode *node) { return node; }
  double total(const std::vector<double> &numbers) {
    return std::accumulate(numbers.begin(), numbers.end(), 0.0);
  }
  void explode() { throw std::runtime_error("bang"); }
  void restart() { last = -1; }
  std::string moodOptions() const { return "Calm\nWild"; }

  int last = 0;
  PhCalledMood mood_ = PhCalledMood::Calm;
};

class PhCalledResource : public PhResource {
public:
  int raise(int by) {
    thread = std::this_thread::get_id();
    return level += by;
  }
  int level = 0;
  std::thread::id thread;
};

PH_REGISTRATION {
  PhEnum<PhCalledMood>("TestCalledMood")
      .value("Calm", PhCalledMood::Calm)
      .value("Wild", PhCalledMood::Wild);
  PhType<PhCalledNode>("TestCalledNode")
      .constructor<>()
      .base<PhGraphNode>()
      .method("add", &PhCalledNode::add)
      .params({"a", "b"})
      .defaults({PhVariant(10)})
      .method("greet", &PhCalledNode::greet)
      .params({"who", "loud"})
      .method("changeMood", &PhCalledNode::changeMood)
      .params({"mood"})
      .method("follow", &PhCalledNode::follow)
      .params({"node"})
      .method("total", &PhCalledNode::total)
      .params({"numbers"})
      .method("explode", &PhCalledNode::explode)
      .method("restart", &PhCalledNode::restart)
      .meta(PhMeta::Internal)
      .method("moodOptions", &PhCalledNode::moodOptions);
  PhType<PhCalledResource>("TestCalledResource")
      .constructor<>()
      .base<PhResource>()
      .method("raise", &PhCalledResource::raise)
      .params({"by"});
}

class PhCallMethodNodeTest : public PhGraphAssetsTest {
protected:
  void SetUp() override {
    PhGraphAssetsTest::SetUp();
    called = add<PhCalledNode>(scene);
    node = add<PhCallMethodNode>(scene);
    done = add<PhPulseCountNode>(scene);
    failed = add<PhPulseCountNode>(scene);
    wire(scene, node, "done", done, "in");
    wire(scene, node, "failed", failed, "in");
    node->setTargetId(called->id());
  }

  static int countOf(const PhGraphNode *counter) {
    const PhVariant &count = counter->findOutput("count")->value();
    return count.isValid() ? static_cast<int>(count.toReal()) : 0;
  }
  void give(const char *input, PhVariant value) {
    auto *port = node->findInput(input);
    ASSERT_NE(port, nullptr) << input;
    port->setValue(std::move(value));
  }
  void pulse() { node->findInput("trigger")->receivePulse(); }
  // Called once, in this graph: the answer is there after the step.
  PhVariant call(const char *method) {
    node->setMethod(method);
    return callAgain();
  }
  PhVariant callAgain() {
    pulse();
    scene.update(0.01);
    return node->findOutput("result")->value();
  }
  std::string error() const {
    return node->findOutput("error")->value().toString();
  }
  int waiting() const {
    return static_cast<int>(node->findOutput("waiting")->value().toReal());
  }

  PhGraphScene scene;
  PhCalledNode *called = nullptr;
  PhCallMethodNode *node = nullptr;
  PhPulseCountNode *done = nullptr;
  PhPulseCountNode *failed = nullptr;
};

} // namespace

TEST_F(PhCallMethodNodeTest, ItsParametersAreInputs) {
  node->setMethod("add");
  ASSERT_TRUE(node->findInput("a"));
  EXPECT_EQ(node->findInput("a")->dataType(), "number");
  EXPECT_EQ(node->findInput("b")->value().toInteger(), 10) << "its default";
  const std::string kept = node->findInput("a")->id();

  node->setMethod("greet");
  EXPECT_FALSE(node->findInput("a"));
  EXPECT_FALSE(node->findInput("b"));
  EXPECT_EQ(node->findInput("who")->dataType(), "string");
  EXPECT_EQ(node->findInput("loud")->dataType(), "bool");
  EXPECT_TRUE(node->findInput("trigger"));

  // As an undo does.
  node->setMethod("add");
  EXPECT_EQ(node->findInput("a")->id(), kept) << "a wire to it holds";
  EXPECT_FALSE(node->findInput("who"));

  node->setMethod("");
  EXPECT_EQ(node->inputCount(), 1u);
  node->setMethod("add");
  node->setTargetId("");
  EXPECT_TRUE(node->findInput("a")) << "not open is no reason to drop a wire";
}

TEST_F(PhCallMethodNodeTest, AWireSurvivesTheMethodChangedAndPutBack) {
  auto *source = add<PhValueNode>(scene);
  source->setValue(4.0);
  node->setMethod("add");
  wire(scene, source, "out", node, "a");
  node->setMethod("greet");
  node->setMethod("add");
  scene.start();
  scene.update(0.01);
  EXPECT_EQ(callAgain().toInteger(), 14) << error();
  scene.stop();
}

TEST_F(PhCallMethodNodeTest, CallsAnObjectOfItsGraphAtOnce) {
  scene.start();
  node->setMethod("add");
  give("a", 5.0);
  EXPECT_EQ(callAgain().toInteger(), 15);
  EXPECT_EQ(called->last, 15);
  EXPECT_EQ(countOf(done), 1);
  EXPECT_EQ(waiting(), 0);
  give("b", 2.0);
  EXPECT_EQ(callAgain().toInteger(), 7);
  scene.update(0.01);
  EXPECT_EQ(countOf(done), 2) << "only when triggered";
  EXPECT_EQ(countOf(failed), 0);
  scene.stop();
}

TEST_F(PhCallMethodNodeTest, TakesWhatAWireCarries) {
  scene.start();
  node->setMethod("greet");
  give("who", PhVariant(std::string("you")));
  give("loud", 1.0);
  EXPECT_EQ(callAgain().toString(), "you!");

  node->setMethod("changeMood");
  give("mood", PhVariant(std::string("Wild")));
  EXPECT_EQ(callAgain().toString(), "Wild") << "an enum by its name, both ways";
  EXPECT_EQ(called->mood_, PhCalledMood::Wild);

  node->setMethod("follow");
  give("node", PhVariant(done->id()));
  EXPECT_EQ(callAgain().toString(), done->id()) << "an object by its id";

  node->setMethod("total");
  give("numbers", PhVariant(std::make_shared<std::vector<PhVariant>>(
                      std::vector<PhVariant>{1.5, 2, 3})));
  EXPECT_DOUBLE_EQ(callAgain().toReal(), 6.5);
  EXPECT_EQ(countOf(failed), 0) << error();
  scene.stop();
}

TEST_F(PhCallMethodNodeTest, SaysWhyItFailed) {
  scene.start();
  EXPECT_FALSE(call("explode").isValid());
  EXPECT_NE(error().find("bang"), std::string::npos) << error();
  EXPECT_EQ(countOf(failed), 1);

  call("nothingLikeIt");
  EXPECT_NE(error().find("nothingLikeIt"), std::string::npos) << error();

  call("follow");
  EXPECT_NE(error().find("node"), std::string::npos) << error();
  give("node", PhVariant(std::string("no such id")));
  callAgain();
  EXPECT_EQ(countOf(failed), 4);

  node->setMethod("changeMood");
  give("mood", PhVariant(std::string("Bored")));
  callAgain();
  EXPECT_EQ(countOf(failed), 5) << "no such mood";

  node->setTargetId("no such object");
  callAgain();
  EXPECT_NE(error().find("no scene"), std::string::npos) << error();
  EXPECT_EQ(node->failureMessage(), error());
  node->setTargetId("");
  callAgain();
  EXPECT_NE(error().find("choose"), std::string::npos) << error();
  EXPECT_EQ(countOf(done), 0);

  node->setTargetId(called->id());
  node->setMethod("add");
  callAgain();
  EXPECT_EQ(error(), "") << "gone with the next that works";
  scene.stop();
}

// ⚠️ An object's lifecycle is the engine's: a graph that stops a node behind
// its scene's back leaves both in a state neither expects.
TEST_F(PhCallMethodNodeTest, WhatTheEngineCallsIsRefused) {
  scene.start();
  called->last = 3;
  // `invoke` and `setProperty` would be the way around the refusal.
  for (const char *method : {"restart", "onStop", "unloadNode", "process",
                             "invoke", "setProperty"}) {
    const int before = countOf(failed);
    call(method);
    EXPECT_EQ(countOf(failed), before + 1) << method;
    EXPECT_NE(error().find("engine itself"), std::string::npos)
        << method << ": " << error();
  }
  EXPECT_EQ(called->last, 3);
  scene.stop();

  const std::string options = node->methodOptions();
  EXPECT_NE(options.find("add\tadd(a, b)\n"), std::string::npos) << options;
  for (const char *hidden : {"restart", "onStop", "invoke", "moodOptions"})
    EXPECT_EQ(options.find(hidden), std::string::npos) << hidden;
}

TEST_F(PhCallMethodNodeTest, CallsAnObjectOfAnotherSceneOnItsThread) {
  auto &server = PhEngine::instance().getSubsystem<PhSceneServer>();
  auto other = std::make_shared<PhGraphScene>();
  auto *there = add<PhCalledNode>(*other);
  ASSERT_TRUE(server.registerScene("called", other));
  const auto runtime = server.findRuntimeForSceneId(other->id());
  ASSERT_TRUE(runtime);
  runtime->setThreaded(false);
  runtime->update();

  node->setTargetId(there->id());
  node->setMethod("add");
  ASSERT_TRUE(node->findInput("a")) << "known by what the scene published";
  EXPECT_NE(node->methodOptions().find("add(a, b)"), std::string::npos);
  scene.start();
  // Three before the scene has its turn: each is called with its own value,
  // and answered on its own.
  for (const double a : {1.0, 2.0, 3.0}) {
    give("a", a);
    pulse();
    scene.update(0.01);
  }
  EXPECT_EQ(waiting(), 3);
  EXPECT_TRUE(node->needsGraphTick());
  EXPECT_EQ(countOf(done), 0);
  EXPECT_EQ(there->last, 0) << "not from this thread";
  runtime->update();
  for (const int sum : {11, 12, 13}) {
    scene.update(0.01);
    EXPECT_EQ(node->findOutput("result")->value().toInteger(), sum);
  }
  EXPECT_EQ(countOf(done), 3);
  EXPECT_FALSE(node->needsGraphTick());

  // Threaded, as an open scene in the editor is.
  runtime->setThreaded(true);
  give("a", 30.0);
  pulse();
  EXPECT_TRUE(eventually([&] {
    scene.update(0.01);
    return countOf(done) == 4;
  }));
  EXPECT_EQ(node->findOutput("result")->value().toInteger(), 40);
  runtime->setThreaded(false);
  scene.stop();
  server.unregisterScene("called");
}

TEST_F(PhCallMethodNodeTest, CallsAnAssetOnTheMainThread) {
  auto asset = std::make_shared<PhCalledResource>();
  node->setAsset(std::static_pointer_cast<PhResource>(asset));
  node->setMethod("raise");
  give("by", 4.0);
  scene.start();
  // A scene steps on a thread of its own in the editor.
  std::thread([&] {
    pulse();
    scene.update(0.01);
  }).join();
  EXPECT_EQ(asset->level, 0);
  EXPECT_EQ(waiting(), 1);
  PhEngine::instance().update();
  EXPECT_EQ(asset->level, 4) << "instead of the object";
  EXPECT_EQ(asset->thread, std::this_thread::get_id());
  scene.update(0.01);
  EXPECT_EQ(node->findOutput("result")->value().toInteger(), 4);
  EXPECT_EQ(countOf(done), 1);
  scene.stop();
}

TEST_F(PhCallMethodNodeTest, IsSavedWithItsInputs) {
  node->setMethod("add");
  give("a", 8.0);
  const std::string input = node->findInput("a")->id();
  const std::string file = (root / "call.scene").string();
  ASSERT_TRUE(scene.saveToFile(file));

  // What it calls is not there as it is read.
  node->setTargetId("");
  PhGraphScene read;
  ASSERT_TRUE(read.loadFromFile(file));
  PhCallMethodNode *found = nullptr;
  for (auto *each : read.graph().nodes())
    if (auto *call = dynamic_cast<PhCallMethodNode *>(each))
      found = call;
  ASSERT_TRUE(found);
  EXPECT_EQ(found->method(), "add");
  ASSERT_TRUE(found->findInput("a"));
  EXPECT_EQ(found->findInput("a")->id(), input);
  EXPECT_DOUBLE_EQ(found->findInput("a")->value().toReal(), 8.0);
}
