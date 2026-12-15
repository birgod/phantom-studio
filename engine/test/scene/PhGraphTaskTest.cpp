// Graphs whose execution is Task: started, stepped with the graph they are in,
// over at their finish or after putting things in order.

#include <scene/graph/PhGraphContainer.hpp>
#include <scene/graph/PhGraphPort.hpp>
#include <scene/graph/PhGraphRun.hpp>
#include <scene/graph/PhGraphValue.hpp>
#include <scene/graph/nodes/flow/PhOnceNode.hpp>
#include <scene/graph/nodes/flow/PhWaitUntilNode.hpp>
#include <scene/graph/nodes/graph/PhGraphInputNode.hpp>
#include <scene/graph/nodes/graph/PhGraphOutputNode.hpp>
#include <scene/graph/nodes/math/PhMathNode.hpp>
#include <scene/graph/nodes/time/PhDelayNode.hpp>
#include <scene/graph/run/PhGraphClaims.hpp>
#include <scene/graph/run/PhGraphLibrary.hpp>
#include <scene/graph/run/PhGraphRunner.hpp>
#include "PhGraphAssetsTest.hpp"

#include <vector>

namespace {

using PhGraphTaskTest = PhGraphAssetsTest;

// The nodes of a Task, and what to wire more to.
struct Work {
  PhGraphInputNode *input;
  PhDelayNode *work;
  PhGraphOutputNode *output;
};

// Works for `seconds`, then finishes; "motor" is what it was given times ten.
Work makeTask(PhGraphScene &scene, double seconds) {
  scene.setExecution(PhGraphExecution::Task);
  Work made{add<PhGraphInputNode>(scene), add<PhDelayNode>(scene),
            add<PhGraphOutputNode>(scene)};
  made.input->setInputs({"speed (number) = 2"});
  made.work->setDelaySeconds(seconds);
  auto *times = add<PhMathNode>(scene);
  times->setOperation(PhMathNode::Operation::Multiply);
  times->findInput("b")->setValue(PhVariant(10.0));
  made.output->setOutputs({"motor (number)"});
  wire(scene, made.input, "speed", times, "a");
  wire(scene, times, "out", made.output, "motor");
  wire(scene, made.input, "started", made.work, "in");
  wire(scene, made.work, "out", made.output, "finish");
  return made;
}

// Ended early, it takes `seconds` to put things in order, and then passes the
// node returned.
void addCleanUp(PhGraphScene &scene, const Work &task, double seconds) {
  auto *tidy = add<PhDelayNode>(scene);
  tidy->setDelaySeconds(seconds);
  auto *tidied = add<PhOnceNode>(scene);
  tidied->setName("Tidied");
  wire(scene, task.input, "stopping", tidy, "in");
  wire(scene, tidy, "out", tidied, "in");
}

void pulse(PhGraphNode *node, const char *input) {
  node->findInput(input)->receivePulse();
}

uint64_t pulses(const PhGraphNode *node, const char *output) {
  return node->findOutput(output)->revision();
}

std::string textOf(const PhGraphNode *node, const char *output) {
  return phValueText(node->findOutput(output)->value());
}

PhGraphNode *inside(PhGraphReferenceNode *part, const char *name) {
  for (auto *node : part->container().getNodes())
    if (node->getName() == name)
      return node;
  return nullptr;
}

uint64_t tidiedTimes(PhGraphReferenceNode *part) {
  return pulses(inside(part, "Tidied"), "out");
}

// Steps of 10 ms until the Task is over; how long that took.
double stepUntilOver(PhGraphScene &scene, PhGraphReferenceNode *part,
                     double most = 5.0) {
  double time = 0.0;
  for (; part->isGoing() && time < most; time += 0.01)
    scene.update(0.01);
  EXPECT_FALSE(part->isGoing());
  return time;
}

void play(PhGraphScene &scene) {
  scene.load();
  scene.start();
  scene.update(0.01);
}

} // namespace

TEST_F(PhGraphTaskTest, StartedItGoesOnToItsFinish) {
  PhGraphScene inner;
  makeTask(inner, 0.1).input->setTimeout(0.0); // no limit
  PhGraphScene scene;
  auto *part = addPart(scene, save("Work", inner));
  play(scene);
  EXPECT_FALSE(part->isGoing());
  // Loaded all the while, so that a start opens no camera; not at work.
  const PhGraphNode *first = inside(part, "Delay");
  EXPECT_TRUE(first->isLoaded());
  EXPECT_FALSE(first->isStarted());

  pulse(part, "start");
  scene.update(0.01);
  EXPECT_TRUE(part->isGoing());
  EXPECT_EQ(textOf(part, "running"), "true");
  EXPECT_EQ(textOf(part, "motor"), "20");
  // What it is given reaches it as it goes.
  part->findInput("speed")->setValue(PhVariant(3.0));
  scene.update(0.01);
  EXPECT_EQ(textOf(part, "motor"), "30");
  // Started again meanwhile, it goes on as it was.
  pulse(part, "start");
  EXPECT_NEAR(stepUntilOver(scene, part), 0.09, 0.025);
  EXPECT_EQ(pulses(part, "done"), 1u);
  EXPECT_EQ(textOf(part, "running"), "false");
  EXPECT_EQ(textOf(part, "motor"), "30");

  // Every start has nodes of its own, with nothing left from the last.
  pulse(part, "start");
  scene.update(0.01);
  EXPECT_NE(inside(part, "Delay"), nullptr);
  EXPECT_TRUE(part->isGoing());
  stepUntilOver(scene, part);
  EXPECT_EQ(pulses(part, "done"), 2u);
  EXPECT_EQ(pulses(part, "failed") + pulses(part, "cancelled"), 0u);
  scene.stop();
}

TEST_F(PhGraphTaskTest, CancelledItPutsThingsInOrderFirst) {
  PhGraphScene inner;
  const Work task = makeTask(inner, 0.05);
  addCleanUp(inner, task, 0.1);
  PhGraphScene scene;
  auto *part = addPart(scene, save("Work", inner));
  play(scene);
  pulse(part, "start");
  scene.update(0.01);
  pulse(part, "cancel");
  scene.update(0.01);
  EXPECT_TRUE(part->isGoing());
  EXPECT_EQ(pulses(part, "cancelled"), 0u);
  // The work comes to its end meanwhile, and leads nowhere any more.
  EXPECT_NEAR(stepUntilOver(scene, part), 0.1, 0.03);
  EXPECT_EQ(pulses(inside(part, "Delay"), "out"), 1u);
  EXPECT_EQ(tidiedTimes(part), 1u);
  EXPECT_EQ(pulses(part, "cancelled"), 1u);
  EXPECT_EQ(pulses(part, "done") + pulses(part, "failed"), 0u);
  scene.stop();
}

TEST_F(PhGraphTaskTest, WithNothingToPutInOrderACancelIsAtOnce) {
  PhGraphScene inner;
  makeTask(inner, 10.0);
  PhGraphScene scene;
  auto *part = addPart(scene, save("Work", inner));
  play(scene);
  pulse(part, "start");
  scene.update(0.01);
  pulse(part, "cancel");
  scene.update(0.01);
  EXPECT_FALSE(part->isGoing());
  EXPECT_EQ(pulses(part, "cancelled"), 1u);
  scene.stop();
}

TEST_F(PhGraphTaskTest, PuttingThingsInOrderHasAnEndToo) {
  PhGraphScene inner;
  const Work task = makeTask(inner, 10.0);
  task.input->setStopTimeout(0.2);
  addCleanUp(inner, task, 100.0);
  PhGraphScene scene;
  auto *part = addPart(scene, save("Work", inner));
  play(scene);
  pulse(part, "start");
  scene.update(0.01);
  pulse(part, "cancel");
  EXPECT_NEAR(stepUntilOver(scene, part), 0.2, 0.04);
  EXPECT_EQ(pulses(part, "cancelled"), 1u);
  scene.stop();
}

TEST_F(PhGraphTaskTest, AFailureAndALimitPutThingsInOrderToo) {
  // A node of it fails, and nothing in it takes that up.
  PhGraphScene inner;
  Work task = makeTask(inner, 10.0);
  addCleanUp(inner, task, 0.05);
  auto *wait = add<PhWaitUntilNode>(inner);
  wait->setTimeout(0.05);
  wire(inner, task.input, "started", wait, "start");
  PhGraphScene scene;
  auto *failing = addPart(scene, save("Fails", inner));
  // It takes longer than it may.
  PhGraphScene slow;
  task = makeTask(slow, 10.0);
  addCleanUp(slow, task, 0.05);
  task.input->setTimeout(0.1);
  auto *late = addPart(scene, save("Late", slow));
  play(scene);
  for (auto *part : {failing, late}) {
    pulse(part, "start");
    scene.update(0.01);
    stepUntilOver(scene, part, 1.0);
    EXPECT_EQ(pulses(part, "failed"), 1u);
    EXPECT_EQ(pulses(part, "done") + pulses(part, "cancelled"), 0u);
    EXPECT_EQ(tidiedTimes(part), 1u);
  }
  EXPECT_EQ(textOf(failing, "error"), "Wait Until: still waiting after 0.05 s");
  EXPECT_EQ(textOf(late, "error"), "took longer than 0.1 s");
  scene.stop();
}

TEST_F(PhGraphTaskTest, WaitUntilGoesOnWhenItsConditionHolds) {
  PhGraphScene scene;
  auto *wait = add<PhWaitUntilNode>(scene);
  play(scene);
  scene.processNode(wait);
  EXPECT_FALSE(wait->waiting());
  pulse(wait, "start");
  scene.processNode(wait);
  for (int i = 0; i < 20; ++i)
    scene.update(0.1);
  EXPECT_TRUE(wait->waiting());
  wait->findInput("condition")->setValue(PhVariant(true));
  scene.update(0.01);
  EXPECT_FALSE(wait->waiting());
  EXPECT_EQ(pulses(wait, "done"), 1u);
  EXPECT_EQ(pulses(wait, "failed"), 0u);
  scene.stop();
}

TEST_F(PhGraphTaskTest, TheGraphStoppingLetsItPutThingsInOrder) {
  PhGraphScene inner;
  const Work task = makeTask(inner, 10.0);
  addCleanUp(inner, task, 0.05);
  PhGraphScene scene;
  auto *part = addPart(scene, save("Work", inner));
  auto *removed = addPart(scene, part->asset());
  auto *next = add<PhOnceNode>(scene);
  wire(scene, part, "cancelled", next, "in");
  play(scene);
  pulse(part, "start");
  pulse(removed, "start");
  scene.update(0.01);
  EXPECT_TRUE(removed->isGoing());

  // So does taking the node out of the graph.
  const auto kept = scene.detachNode(removed);
  EXPECT_FALSE(removed->isGoing());
  EXPECT_EQ(tidiedTimes(removed), 1u);
  EXPECT_TRUE(part->isGoing());

  scene.stop();
  EXPECT_FALSE(part->isGoing());
  EXPECT_EQ(tidiedTimes(part), 1u);
  // A graph that stops starts nothing new.
  EXPECT_EQ(next->pulseCount(), 0u);
}

TEST_F(PhGraphTaskTest, StartedAgainItMayStartOver) {
  PhGraphScene inner;
  const Work task = makeTask(inner, 0.1);
  task.input->setWhenRunning(PhGraphWhenRunning::Restart);
  addCleanUp(inner, task, 0.05);
  PhGraphScene scene;
  auto *part = addPart(scene, save("Work", inner));
  play(scene);
  pulse(part, "start");
  for (int i = 0; i < 5; ++i)
    scene.update(0.01);
  pulse(part, "start");
  // The clean-up, then the whole of it.
  EXPECT_NEAR(stepUntilOver(scene, part), 0.15, 0.04);
  EXPECT_EQ(pulses(part, "done"), 1u);
  EXPECT_EQ(pulses(part, "cancelled"), 0u);
  scene.stop();
}

TEST_F(PhGraphTaskTest, WhatOneHasToItselfAnotherDoesNotGet) {
  PhGraphScene inner;
  const Work task = makeTask(inner, 0.1);
  task.input->setInputs({"speed (number) = 2", "arm (asset) = Left Arm"});
  task.input->setExclusive({"arm"});
  const std::string path = save("Grasp", inner);

  PhGraphScene scene;
  auto *grasp = addPart(scene, path);
  grasp->setName("Grasp");
  auto *place = addPart(scene, path);
  auto *other = addPart(scene, path);
  other->findInput("arm")->setValue(PhVariant(std::string("Right Arm")));
  play(scene);
  pulse(grasp, "start");
  scene.update(0.01);
  pulse(place, "start");
  pulse(other, "start");
  scene.update(0.01);
  EXPECT_TRUE(grasp->isGoing());
  EXPECT_TRUE(other->isGoing());
  EXPECT_FALSE(place->isGoing());
  EXPECT_EQ(pulses(place, "failed"), 1u);
  EXPECT_EQ(textOf(place, "error"), "\"Left Arm\" is in use by \"Grasp\"");
  // Let go of at the end.
  stepUntilOver(scene, grasp);
  pulse(place, "start");
  scene.update(0.01);
  EXPECT_TRUE(place->isGoing());
  EXPECT_EQ(textOf(place, "error"), "");
  scene.stop();

  // An asset of the project is one thing, however it is written.
  auto &claims = workflows().claims();
  const std::string id = PhEngine::getInstance()
                             .getSubsystem<PhAssetServer>()
                             .assetByPath(path)
                             .id;
  claims.readAssets();
  const auto run = std::make_shared<PhGraphRun>();
  EXPECT_EQ(claims.take({id}, run, "One"), "");
  for (const std::string &written : {path, id, std::string("Grasp")})
    EXPECT_EQ(claims.take({written}, std::make_shared<PhGraphRun>(), "Two"),
              "\"Grasp\" is in use by \"One\"");
  claims.release(run);

  // A part of one that has it may use it, and not two of them at once.
  PhGraphScene whole;
  whole.setExecution(PhGraphExecution::Task);
  auto *input = add<PhGraphInputNode>(whole);
  input->setExclusive({"Left Arm"});
  for (const char *name : {"One", "Two"}) {
    auto *part = addPart(whole, path);
    part->setName(name);
    wire(whole, input, "started", part, "start");
  }
  PhGraphScene outer;
  auto *both = addPart(outer, save("Whole", whole));
  play(outer);
  pulse(both, "start");
  outer.update(0.01);
  auto *one = dynamic_cast<PhGraphReferenceNode *>(inside(both, "One"));
  auto *two = dynamic_cast<PhGraphReferenceNode *>(inside(both, "Two"));
  EXPECT_NE(one->isGoing(), two->isGoing());
  stepUntilOver(outer, both);
  outer.stop();
}

TEST_F(PhGraphTaskTest, WhatGoesOnInItEndsBeforeItDoes) {
  PhGraphScene inner;
  Work task = makeTask(inner, 10.0);
  addCleanUp(inner, task, 0.1);
  const std::string path = save("Grasp", inner);

  PhGraphScene middle;
  task = makeTask(middle, 0.05);
  addCleanUp(middle, task, 0.1);
  auto *grasp = addPart(middle, path);
  grasp->setName("Grasp");
  wire(middle, task.input, "started", grasp, "start");

  PhGraphScene scene;
  auto *part = addPart(scene, save("Pick", middle));
  play(scene);
  pulse(part, "start");
  scene.update(0.01);
  grasp = dynamic_cast<PhGraphReferenceNode *>(inside(part, "Grasp"));
  ASSERT_TRUE(grasp->isGoing());
  pulse(part, "cancel");
  while (grasp->isGoing()) {
    scene.update(0.01);
    EXPECT_FALSE(inside(part, "Tidied")->findInput("in")->value().isValid());
  }
  EXPECT_EQ(tidiedTimes(grasp), 1u);
  EXPECT_NEAR(stepUntilOver(scene, part), 0.1, 0.04);
  EXPECT_EQ(tidiedTimes(part), 1u);

  // Finishing, it leaves nothing at work behind either.
  pulse(part, "start");
  scene.update(0.01);
  stepUntilOver(scene, part);
  grasp = dynamic_cast<PhGraphReferenceNode *>(inside(part, "Grasp"));
  EXPECT_EQ(tidiedTimes(grasp), 1u);
  EXPECT_EQ(tidiedTimes(part), 0u);
  EXPECT_EQ(pulses(part, "done"), 1u);
  scene.stop();
}

TEST_F(PhGraphTaskTest, PulsesGoInAndComeOut) {
  PhGraphScene inner;
  const Work task = makeTask(inner, 10.0);
  task.input->setInputs({"go (pulse)"});
  task.output->setOutputs({"went (pulse)"});
  auto *once = add<PhOnceNode>(inner);
  wire(inner, task.input, "go", once, "in");
  wire(inner, once, "out", task.output, "went");
  PhGraphScene scene;
  auto *part = addPart(scene, save("Work", inner));
  play(scene);
  // To one that is not going on they are lost.
  pulse(part, "go");
  scene.update(0.01);
  pulse(part, "start");
  scene.update(0.01);
  scene.update(0.01);
  EXPECT_EQ(pulses(part, "went"), 0u);
  pulse(part, "go");
  scene.update(0.01);
  scene.update(0.01);
  EXPECT_EQ(pulses(part, "went"), 1u);
  EXPECT_TRUE(part->isGoing());
  scene.stop();
}

TEST_F(PhGraphTaskTest, SavedWhileItGoesOnItIsTheNewOneNextTime) {
  PhGraphScene inner;
  makeTask(inner, 0.2);
  const std::string path = save("Work", inner);
  PhGraphScene scene;
  auto *part = addPart(scene, path);
  play(scene);
  pulse(part, "start");
  scene.update(0.01);
  const std::string id = inside(part, "Delay")->getId();

  PhGraphScene changed;
  makeTask(changed, 0.2).output->setOutputs({"motor (number)", "more"});
  // The time stamp of a file is what tells.
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  save("Work", changed);
  ASSERT_TRUE(workflows().library().refresh(false));
  scene.refreshParts();
  scene.update(0.01);
  ASSERT_TRUE(part->isGoing());
  EXPECT_EQ(inside(part, "Delay")->getId(), id);
  EXPECT_EQ(part->findOutput("more"), nullptr);
  stepUntilOver(scene, part);
  scene.update(0.01);
  EXPECT_NE(part->findOutput("more"), nullptr);
  EXPECT_EQ(pulses(part, "done"), 1u);

  // Another graph chosen meanwhile waits its turn as well.
  PhGraphScene other;
  makeTask(other, 0.1).output->setOutputs({"other"});
  const std::string otherPath = save("Other", other);
  pulse(part, "start");
  scene.update(0.01);
  part->setAsset(otherPath);
  scene.update(0.01);
  EXPECT_TRUE(part->isGoing());
  EXPECT_EQ(part->findOutput("other"), nullptr);
  stepUntilOver(scene, part);
  scene.update(0.01);
  EXPECT_NE(part->findOutput("other"), nullptr);
  EXPECT_EQ(part->findOutput("more"), nullptr);
  scene.stop();
}

TEST_F(PhGraphTaskTest, AWorkflowHasTasksToo) {
  PhGraphScene inner;
  makeTask(inner, 0.05);
  const std::string path = save("Work", inner);
  PhGraphScene scene;
  scene.setExecution(PhGraphExecution::PerEvent);
  auto *input = add<PhGraphInputNode>(scene);
  auto *part = addPart(scene, path);
  auto *output = add<PhGraphOutputNode>(scene);
  wire(scene, input, "started", part, "start");
  wire(scene, part, "motor", output, "result");
  wire(scene, part, "done", output, "finish");
  PhGraphRunRequest request;
  request.definition = std::make_shared<PhGraphDefinition>(
      phReadGraph(scene.saveArchive(), "Test"));
  const PhGraphRunInfo run = phRunGraph(request);
  EXPECT_EQ(run.state, PhGraphRunState::Succeeded) << run.error;
  EXPECT_EQ(phValueText(phValueAt(run.output, "result").value_or(PhVariant())),
            "20");
}

TEST_F(PhGraphTaskTest, OpenItsButtonTriesIt) {
  PhGraphScene scene;
  const Work task = makeTask(scene, 0.05);
  addCleanUp(scene, task, 0.05);
  task.input->setSample(R"({"speed": 4})");
  play(scene);
  EXPECT_EQ(scene.run(), nullptr);
  scene.processNode(task.input);
  scene.update(0.01);
  ASSERT_NE(scene.run(), nullptr);
  EXPECT_EQ(textOf(task.input, "speed"), "4");
  for (int i = 0; i < 10; ++i)
    scene.update(0.01);
  EXPECT_EQ(scene.run(), nullptr);
  EXPECT_EQ(scene.taskInfo().state, PhGraphRunState::Succeeded);
  EXPECT_EQ(
      phValueText(
          phValueAt(scene.taskInfo().output, "motor").value_or(PhVariant())),
      "40");
  // Stopped in the middle, it puts things in order as a node of it would.
  scene.processNode(task.input);
  scene.update(0.01);
  scene.stop();
  EXPECT_EQ(scene.taskInfo().state, PhGraphRunState::Stopped);
  for (const auto *node : scene.getNodes())
    if (node->getName() == "Tidied") {
      EXPECT_EQ(pulses(node, "out"), 1u);
    }
}

TEST_F(PhGraphTaskTest, ANewOneIsReadyToStart) {
  auto &assets = PhEngine::getInstance().getSubsystem<PhAssetServer>();
  const std::string path = "assets://New Task.asset";
  ASSERT_TRUE(assets.createAsset("GraphScene", path, "", "Task"));
  PhGraphScene scene;
  auto *part = addPart(scene, path);
  play(scene);
  EXPECT_EQ(part->status().severity, PhSeverity::Ok) << part->status().message;
  pulse(part, "start");
  for (int i = 0; i < 20; ++i)
    scene.update(0.01);
  const double progress = part->findOutput("progress")->value().toReal();
  EXPECT_GT(progress, 0.0);
  EXPECT_LT(progress, 1.0);
  stepUntilOver(scene, part);
  EXPECT_EQ(pulses(part, "done"), 1u);
  EXPECT_EQ(textOf(part, "progress"), "1");
  scene.stop();
}

TEST_F(PhGraphTaskTest, WhatItCannotBeItSays) {
  PhGraphScene inner;
  const Work task = makeTask(inner, 0.1);
  task.output->setOutputs({"cancelled"});
  PhGraphScene scene;
  EXPECT_NE(addPart(scene, save("Taken", inner))
                ->status()
                .message.find("\"cancelled\""),
            std::string::npos);

  // With nowhere to start from.
  PhGraphScene empty;
  empty.setExecution(PhGraphExecution::Task);
  add<PhGraphOutputNode>(empty);
  auto *part = addPart(scene, save("Empty", empty));
  play(scene);
  pulse(part, "start");
  scene.update(0.01);
  EXPECT_EQ(pulses(part, "failed"), 1u);
  EXPECT_EQ(textOf(part, "error"), "it has no Graph Input to start from");
  scene.stop();

  const std::string id = workflows().start(part->asset(), {});
  EXPECT_TRUE(eventually([&] { return workflows().getRun(id).isOver(); }));
  EXPECT_EQ(workflows().getRun(id).state, PhGraphRunState::Failed);
  EXPECT_FALSE(workflows().getRun(id).error.empty());
}

TEST_F(PhGraphTaskTest, TheServerRunsOneForWhoeverIsNotAGraph) {
  PhGraphScene inner;
  Work task = makeTask(inner, 0.1);
  task.input->setDescription("Picks the ball up.");
  const std::string path = save("Pick", inner);
  auto given = std::make_shared<std::map<std::string, PhVariant>>();
  (*given)["speed"] = PhVariant(4.0);
  std::string id = workflows().start(path, PhVariant(given));
  ASSERT_TRUE(eventually([&] { return workflows().getRun(id).isOver(); }));
  PhGraphRunInfo run = workflows().getRun(id);
  EXPECT_EQ(run.state, PhGraphRunState::Succeeded) << run.error;
  EXPECT_EQ(phValueText(phValueAt(run.output, "motor").value_or(PhVariant())),
            "40");
  EXPECT_GT(run.duration, 0.05);

  // Meanwhile it tells where it is; stopped, it puts things in order first,
  // and nobody else gets what it has to itself.
  PhGraphScene slow;
  task = makeTask(slow, 60.0);
  task.input->setInputs({"speed (number) = 2", "arm (asset) = Left Arm"});
  task.input->setExclusive({"arm"});
  task.output->setOutputs({"motor (number)", "parked"});
  auto *tidy = add<PhDelayNode>(slow);
  tidy->setDelaySeconds(0.1);
  auto *parked = add<PhPulseCountNode>(slow);
  wire(slow, task.input, "stopping", tidy, "in");
  wire(slow, tidy, "out", parked, "in");
  wire(slow, parked, "count", task.output, "parked");
  const std::string slowPath = save("Slow", slow);
  id = workflows().start(slowPath, {});
  const auto at = [&](const char *name) {
    return phValueAt(workflows().getRun(id).output, name).value_or(PhVariant());
  };
  ASSERT_TRUE(eventually([&] { return at("motor").isValid(); }));
  EXPECT_EQ(workflows().getRun(id).state, PhGraphRunState::Running);
  const std::string second = workflows().start(slowPath, {});
  ASSERT_TRUE(eventually([&] { return workflows().getRun(second).isOver(); }));
  EXPECT_EQ(workflows().getRun(second).state, PhGraphRunState::Failed);
  EXPECT_NE(workflows().getRun(second).error.find("in use by"),
            std::string::npos);
  EXPECT_TRUE(workflows().stop(id));
  ASSERT_TRUE(eventually([&] { return workflows().getRun(id).isOver(); }));
  EXPECT_EQ(workflows().getRun(id).state, PhGraphRunState::Stopped);
  EXPECT_TRUE(at("parked").isValid());

  // One that never ends is not one to run, and says so in the list.
  PhGraphScene endless;
  add<PhGraphInputNode>(endless);
  const std::string endlessPath = save("Endless", endless);
  id = workflows().start(endlessPath, {});
  ASSERT_TRUE(eventually([&] { return workflows().getRun(id).isOver(); }));
  EXPECT_NE(workflows().getRun(id).error.find("runs continuously"),
            std::string::npos);

  std::string listed;
  for (const auto &graph : workflows().getGraphs())
    listed += phValueText(graph) + "\n";
  EXPECT_NE(listed.find("Picks the ball up."), std::string::npos) << listed;
  EXPECT_NE(listed.find("\"Task\""), std::string::npos) << listed;
  EXPECT_NE(listed.find("\"speed\""), std::string::npos) << listed;
}
