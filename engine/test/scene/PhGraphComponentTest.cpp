// A graph of the project on a node of a 3D, a 2D and a Composite scene: the
// same component in each.

#include <reflection/PhTypeRegistry.hpp>
#include <scene/2d/PhNode2d.hpp>
#include <scene/2d/PhScene2d.hpp>
#include <scene/2d/components/PhGraphComponent2d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhGraphComponent3d.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhGraphLayerComponent.hpp>
#include <scene/graph/PhGraphPort.hpp>
#include <scene/graph/PhGraphValue.hpp>
#include <scene/graph/nodes/graph/PhGraphInputNode.hpp>
#include <scene/graph/nodes/graph/PhGraphOutputNode.hpp>
#include <scene/graph/nodes/math/PhMathNode.hpp>
#include <scene/graph/nodes/time/PhDelayNode.hpp>
#include <scene/graph/run/PhGraphLibrary.hpp>
#include "PhGraphAssetsTest.hpp"

#include <vector>

namespace {

struct In3d {
  using Scene = PhScene3d;
  using Component = PhGraphComponent3d;
  static PhNode3d *addNode(Scene &scene, const char *name) {
    return scene.createNode(name);
  }
  static PhNode3d *root(Scene &scene) { return scene.getRootNode(); }
};
struct In2d {
  using Scene = PhScene2d;
  using Component = PhGraphComponent2d;
  static PhNode2d *addNode(Scene &scene, const char *name) {
    return scene.createNode(name);
  }
  static PhNode2d *root(Scene &scene) { return scene.getRootNode(); }
};
struct InComposite {
  using Scene = PhSceneComposite;
  using Component = PhGraphLayerComponent;
  static PhLayer *addNode(Scene &scene, const char *name) {
    return scene.getRootLayer()->createChild(name);
  }
  static PhLayer *root(Scene &scene) { return scene.getRootLayer(); }
};

template <typename Kind> class PhGraphComponentTest : public PhGraphAssetsTest {
protected:
  using Component = typename Kind::Component;

  typename Kind::Scene scene;

  Component *put(const std::string &graph, const char *node = "Robot") {
    auto component = std::make_shared<Component>();
    auto *raw = component.get();
    Kind::addNode(scene, node)->addComponent(std::move(component));
    raw->setGraph(graph);
    raw->finished().connect(
        [this](const PhGraphRunInfo &run) { ends.push_back(run); });
    return raw;
  }
  void play() {
    scene.load();
    scene.start();
    scene.update(0.01);
  }
  void step(double seconds) {
    for (; seconds > 1e-9; seconds -= 0.01)
      scene.update(0.01);
  }
  static std::string text(const PhVariant &value) { return phValueText(value); }

  std::vector<PhGraphRunInfo> ends;
};

using Kinds = ::testing::Types<In3d, In2d, InComposite>;
TYPED_TEST_SUITE(PhGraphComponentTest, Kinds);

// Works for `seconds`; "motor" is ten times the speed, "at" the node it is
// given. Ended early, it says "parked" once it has put things in order.
void makeTask(PhGraphScene &scene, double seconds) {
  scene.setExecution(PhGraphExecution::Task);
  auto *input = add<PhGraphInputNode>(scene);
  input->setInputs({"speed (number) = 2: how fast", "robot (node)"});
  auto *work = add<PhDelayNode>(scene);
  work->setDelaySeconds(seconds);
  auto *times = add<PhMathNode>(scene);
  times->setOperation(PhMathNode::Operation::Multiply);
  times->findInput("b")->setValue(PhVariant(10.0));
  auto *tidy = add<PhDelayNode>(scene);
  tidy->setDelaySeconds(0.05);
  auto *parked = add<PhPulseCountNode>(scene);
  auto *output = add<PhGraphOutputNode>(scene);
  output->setOutputs({"motor (number)", "at (node)", "parked"});
  wire(scene, input, "speed", times, "a");
  wire(scene, times, "out", output, "motor");
  wire(scene, input, "robot", output, "at");
  wire(scene, input, "started", work, "in");
  wire(scene, work, "out", output, "finish");
  wire(scene, input, "stopping", tidy, "in");
  wire(scene, tidy, "out", parked, "in");
  wire(scene, parked, "count", output, "parked");
}

bool parked(const PhGraphRunInfo &run) {
  return phValueAt(run.output, "parked").value_or(PhVariant()).isValid();
}

} // namespace

TYPED_TEST(PhGraphComponentTest, ATaskRunsToItsEndEachTimeItIsStarted) {
  PhGraphScene graph;
  makeTask(graph, 0.1);
  auto *task = this->put(this->save("Grasp", graph));
  EXPECT_EQ(task->status().severity, PhSeverity::Ok) << task->status().message;
  task->start(); // nothing plays yet
  EXPECT_FALSE(task->running());
  this->play();
  EXPECT_TRUE(task->running());
  EXPECT_EQ(this->text(task->output("motor")), "20");
  // The node it is on, when no other is given.
  EXPECT_EQ(this->text(task->output("at")), task->ownerNode()->getId());
  // What it is given reaches it as it goes.
  task->setInput("speed", PhVariant(3.0));
  this->step(0.02);
  EXPECT_EQ(this->text(task->output("motor")), "30");
  EXPECT_TRUE(this->ends.empty());
  this->step(0.15);
  EXPECT_FALSE(task->running());
  ASSERT_EQ(this->ends.size(), 1u);
  EXPECT_EQ(this->ends[0].state, PhGraphRunState::Succeeded);
  EXPECT_EQ(this->ends[0].graph, "Grasp");
  EXPECT_NEAR(this->ends[0].duration, 0.1, 0.03);
  EXPECT_EQ(this->text(
                phValueAt(this->ends[0].output, "motor").value_or(PhVariant())),
            "30");

  // Without a value an input is the graph's own default again.
  task->setInput("speed", PhVariant());
  task->setInput("robot", PhVariant(std::string("other")));
  task->start();
  this->step(0.02);
  EXPECT_TRUE(task->running());
  EXPECT_EQ(this->text(task->output("motor")), "20");
  EXPECT_EQ(this->text(task->output("at")), "other");
  this->step(0.15);
  EXPECT_EQ(this->ends.size(), 2u);
  this->scene.stop();
  EXPECT_EQ(this->ends.size(), 2u);
}

TYPED_TEST(PhGraphComponentTest, EndedEarlyItCleansUp) {
  PhGraphScene graph;
  makeTask(graph, 10.0);
  auto *task = this->put(this->save("Grasp", graph));
  task->setStartsWithScene(false);
  this->play();
  EXPECT_FALSE(task->running());
  task->start();
  this->step(0.02);
  task->cancel();
  this->step(0.02);
  EXPECT_TRUE(task->running());
  EXPECT_TRUE(this->ends.empty());
  this->step(0.1);
  EXPECT_FALSE(task->running());

  // Switched off, and with the scene, it has cleaned up before it returns.
  task->start();
  this->step(0.02);
  task->ownerNode()->setActive(false);
  this->step(0.02);
  EXPECT_FALSE(task->running());
  EXPECT_EQ(this->ends.size(), 2u);
  task->start();
  this->step(0.02);
  EXPECT_FALSE(task->running());
  task->ownerNode()->setActive(true);
  this->step(0.02);
  EXPECT_FALSE(task->running());
  task->start();
  this->step(0.02);
  EXPECT_TRUE(task->running());
  this->scene.stop();
  EXPECT_FALSE(task->running());
  ASSERT_EQ(this->ends.size(), 3u);
  for (const auto &end : this->ends) {
    EXPECT_EQ(end.state, PhGraphRunState::Stopped);
    EXPECT_TRUE(parked(end));
  }
}

TYPED_TEST(PhGraphComponentTest, AContinuousOneIsOnOrOff) {
  PhGraphScene graph;
  auto *input = add<PhGraphInputNode>(graph);
  input->setInputs({"a (number) = 1"});
  auto *sum = add<PhMathNode>(graph);
  sum->findInput("b")->setValue(PhVariant(1.0));
  auto *output = add<PhGraphOutputNode>(graph);
  output->setOutputs({"sum (number)"});
  wire(graph, input, "a", sum, "a");
  wire(graph, sum, "out", output, "sum");
  auto *on = this->put(this->save("Sum", graph));
  this->play();
  EXPECT_TRUE(on->running());
  EXPECT_EQ(this->text(on->output("sum")), "2");
  on->cancel();
  on->setInput("a", PhVariant(5.0));
  this->step(0.02);
  EXPECT_FALSE(on->running());
  EXPECT_EQ(this->text(on->output("sum")), "2");
  on->start();
  this->step(0.02);
  EXPECT_EQ(this->text(on->output("sum")), "6");
  this->scene.stop();
  EXPECT_TRUE(this->ends.empty());
}

TYPED_TEST(PhGraphComponentTest, AGraphPerEventIsCalled) {
  PhGraphScene graph;
  graph.setExecution(PhGraphExecution::PerEvent);
  auto *input = add<PhGraphInputNode>(graph);
  input->setInputs({"text"});
  auto *output = add<PhGraphOutputNode>(graph);
  wire(graph, input, "text", output, "result");
  wire(graph, input, "started", output, "finish");
  auto *call = this->put(this->save("Echo", graph));
  call->setStartsWithScene(false);
  call->setInput("text", PhVariant(std::string("hello")));
  this->play();
  EXPECT_FALSE(call->running());
  call->start();
  EXPECT_TRUE(call->running());
  ASSERT_TRUE(this->eventually([&] {
    this->scene.update(0.01);
    return !this->ends.empty();
  }));
  EXPECT_FALSE(call->running());
  EXPECT_EQ(this->ends[0].state, PhGraphRunState::Succeeded);
  EXPECT_EQ(this->text(call->output("result")), "hello");
  this->scene.stop();
}

TYPED_TEST(PhGraphComponentTest, WhatItIsGivenIsSavedWithTheScene) {
  PhGraphScene graph;
  makeTask(graph, 0.1);
  auto *task = this->put(this->save("Grasp", graph));
  task->setStartsWithScene(false);
  task->setInput("speed", PhVariant(4.5));
  const std::string graphId = task->graph();
  const std::string file = (this->root / "scene.yaml").string();
  ASSERT_TRUE(this->scene.saveToFile(file));

  typename TypeParam::Scene read;
  ASSERT_TRUE(read.loadFromFile(file));
  typename TypeParam::Component *same = nullptr;
  for (auto *node : TypeParam::root(read)->getChildren())
    for (auto *component :
         node->template getComponents<typename TypeParam::Component>())
      same = component;
  ASSERT_NE(same, nullptr);
  EXPECT_EQ(same->graph(), graphId);
  EXPECT_FALSE(same->startsWithScene());
  EXPECT_EQ(
      this->text(phValueAt(same->inputs(), "speed").value_or(PhVariant())),
      "4.5");
}

TYPED_TEST(PhGraphComponentTest, AChangedFileIsTakenUp) {
  PhGraphScene graph;
  makeTask(graph, 10.0);
  const std::string path = this->save("Grasp", graph);
  auto *task = this->put(path);
  this->play();
  ASSERT_TRUE(task->running());

  PhGraphScene other;
  makeTask(other, 0.05);
  for (auto *node : other.getNodes())
    if (auto *input = dynamic_cast<PhGraphInputNode *>(node))
      input->setInputs({"speed (number) = 7", "robot (node)", "more"});
  // The time stamp of a file is what tells.
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  this->save("Grasp", other);
  ASSERT_TRUE(this->workflows().library().refresh(false));
  task->onUpdateContent();
  this->step(0.02);
  // What goes on goes on as it was.
  EXPECT_TRUE(task->running());
  EXPECT_EQ(this->text(task->output("motor")), "20");
  task->cancel();
  this->step(0.1);
  EXPECT_EQ(this->ends.size(), 1u);
  task->start();
  this->step(0.02);
  EXPECT_EQ(this->text(task->output("motor")), "70");
  this->step(0.1);
  ASSERT_EQ(this->ends.size(), 2u);
  EXPECT_EQ(this->ends[1].state, PhGraphRunState::Succeeded);
  EXPECT_NE(phValueText(task->parameters()).find("\"more\""),
            std::string::npos);

  // None at all.
  task->setGraph("");
  this->step(0.02);
  EXPECT_FALSE(task->running());
  EXPECT_EQ(task->status().severity, PhSeverity::Info);
  this->scene.stop();
}

TYPED_TEST(PhGraphComponentTest, AFailureSaysWhyUntilTheNextStart) {
  PhGraphScene graph;
  makeTask(graph, 10.0);
  for (auto *node : graph.getNodes())
    if (auto *input = dynamic_cast<PhGraphInputNode *>(node))
      input->setTimeout(0.1);
  auto *task = this->put(this->save("Late", graph));
  this->play();
  this->step(0.3);
  EXPECT_FALSE(task->running());
  ASSERT_EQ(this->ends.size(), 1u);
  EXPECT_EQ(this->ends[0].state, PhGraphRunState::Failed);
  EXPECT_EQ(this->ends[0].error, "took longer than 0.1 s");
  EXPECT_EQ(task->error(), "took longer than 0.1 s");
  task->start();
  this->step(0.02);
  EXPECT_EQ(task->error(), "");
  this->scene.stop();
}
