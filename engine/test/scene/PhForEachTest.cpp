// For Each, Wait All and Fail, and what is kept of a run to look into.

#include <command/graph/PhGroupNodesCommand.hpp>
#include <command/graph/PhTurnIntoForEachCommand.hpp>
#include <command/graph/PhUngroupNodesCommand.hpp>
#include <core/PhLog.hpp>
#include <graph/PhGraphArchive.hpp>
#include <graph/PhGraphContainer.hpp>
#include <graph/PhGraphInterfaceNode.hpp>
#include <graph/PhGraphValue.hpp>
#include <graph/nodes/flow/PhFailNode.hpp>
#include <graph/nodes/flow/PhForEachNode.hpp>
#include <graph/nodes/flow/PhIfNode.hpp>
#include <graph/nodes/flow/PhWaitAllNode.hpp>
#include <graph/nodes/graph/PhGraphInputNode.hpp>
#include <graph/nodes/graph/PhGraphOutputNode.hpp>
#include <graph/nodes/text/PhFormatTextNode.hpp>
#include <graph/nodes/time/PhDelayNode.hpp>
#include <graph/nodes/time/PhTickNode.hpp>
#include <graph/run/PhGraphConversion.hpp>
#include "PhGraphAssetsTest.hpp"

#include <algorithm>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

using PhForEachTest = PhGraphAssetsTest;
using Clock = std::chrono::steady_clock;

// {name, price, qty} -> {name, total}; without a price it fails. `ms` passes
// before it is done.
class PhTotalNode : public PhGraphNode {
public:
  PhTotalNode() {
    setName("Total");
    setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
    addExecInput("in");
    addInput("item", "json");
    addInput("ms", "number");
    addOutput("line", "json");
    addOutput("isLarge", "bool");
    addExecOutput("done");
    addExecOutput("failed");
  }
  ~PhTotalNode() override { leave(); }

  static inline int atWork = 0;
  static inline int most = 0;

  bool needsGraphTick() const override { return _isBusy; }
  std::string failureMessage() const override { return _why; }

  void process() override {
    if (!_isBusy) {
      const uint64_t seen = findInput("in")->revision();
      if (std::exchange(_seen, seen) == seen)
        return;
      _isBusy = true;
      most = std::max(most, ++atWork);
      _until = Clock::now() + std::chrono::milliseconds(
                                  findInput("ms")->value().isValid()
                                      ? findInput("ms")->value().toInteger()
                                      : 0);
    }
    if (Clock::now() < _until)
      return;
    leave();
    const PhVariant item = findInput("item")->value();
    const auto price = phValueAt(item, "price");
    if (!price || !price->isNumeric()) {
      _why = "no price for " + phValueText(phValueAt(item, "name").value());
      trigger("failed");
      return;
    }
    const double total = price->toReal() * phValueAt(item, "qty")->toReal();
    auto line = std::make_shared<std::map<std::string, PhVariant>>();
    (*line)["name"] = *phValueAt(item, "name");
    (*line)["total"] = PhVariant(static_cast<int64_t>(total));
    findOutput("line")->setValue(PhVariant(line));
    findOutput("isLarge")->setValue(PhVariant(total >= 100.0));
    trigger("done");
  }

private:
  void leave() {
    if (std::exchange(_isBusy, false))
      --atWork;
  }
  uint64_t _seen = 0;
  bool _isBusy = false;
  Clock::time_point _until;
  std::string _why;
};

class PhTidiedNode : public PhGraphNode {
public:
  PhTidiedNode() {
    setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
    addExecInput("in");
  }
  static inline int times = 0;
  void process() override { ++times; }
};

PH_REGISTRATION {
  PhType<PhTidiedNode>("TestTidiedNode").constructor<>().base<PhGraphNode>();
  PhType<PhTotalNode>("TestTotalNode").constructor<>().base<PhGraphNode>();
}

PhVariant json(const std::string &text) {
  return phValueFromJson(text).value_or(PhVariant());
}

const char *kNormal =
    R"({"items":[{"name":"A","price":100,"qty":3},{"name":"B","price":20,"qty":2},{"name":"C","price":500,"qty":1}]})";
const char *kBad =
    R"({"items":[{"name":"A","price":100,"qty":3},{"name":"B","price":null,"qty":2},{"name":"C","price":500,"qty":1}]})";

void wireIn(PhContainerNode *group, PhGraphNode *from, const char *output,
            PhGraphNode *to, const char *input) {
  ASSERT_NE(group->container().connect(from->findOutput(output),
                                       to->findInput(input)),
            nullptr)
      << output << " -> " << input;
}

template <typename T> T *addIn(PhContainerNode *group) {
  return static_cast<T *>(group->addNode(std::make_shared<T>()));
}

struct Lists {
  PhGraphInputNode *input;
  PhForEachNode *each;
  PhTotalNode *total;
  PhGraphOutputNode *output;
};

// items -> For Each [Total] -> kept, count. `keepLarge`: only totals from 100.
Lists makeLists(PhGraphScene &scene, bool keepLarge) {
  scene.setExecution(PhGraphExecution::OneShot);
  Lists made{add<PhGraphInputNode>(scene), add<PhForEachNode>(scene), nullptr,
             add<PhGraphOutputNode>(scene)};
  made.input->setParameters({"items (json)"});
  made.output->setResults({"kept", "count", "failedCount"});
  auto *each = made.each;
  made.total = addIn<PhTotalNode>(each);
  wireIn(each, each->inputAnchor(), "each", made.total, "in");
  wireIn(each, each->inputAnchor(), "item", made.total, "item");
  wireIn(each, made.total, "line", each->outputAnchor(), "result");
  if (keepLarge) {
    auto *isLarge = addIn<PhIfNode>(each);
    wireIn(each, made.total, "isLarge", isLarge, "condition");
    wireIn(each, made.total, "done", isLarge, "in");
    wireIn(each, isLarge, "true", each->outputAnchor(), "keep");
  }
  wire(scene, made.input, "started", each, "start");
  wire(scene, made.input, "items", each, "items");
  wire(scene, each, "results", made.output, "kept");
  wire(scene, each, "count", made.output, "count");
  wire(scene, each, "failedCount", made.output, "failedCount");
  wire(scene, each, "done", made.output, "finish");
  return made;
}

PhGraphRunInfo runOnce(PhGraphRunServer &server, const PhGraphScene &scene,
                       const PhGraphNode *trigger, const std::string &input) {
  const std::string id =
      server.startGraph(scene.graph(), *trigger, json(input));
  const auto end = Clock::now() + std::chrono::seconds(20);
  while (!server.getRun(id).isOver() && Clock::now() < end)
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  return server.getRun(id);
}

// What reached the log, written from the thread a run is carried out on.
class LockedSink : public PhLog::Sink {
public:
  void write(const PhLog::Record &record) override {
    std::lock_guard lock(_mutex);
    _lines.emplace_back(record.message);
  }

  bool waitFor(const std::string &part) {
    const auto end = Clock::now() + std::chrono::seconds(2);
    do {
      {
        std::lock_guard lock(_mutex);
        for (const auto &line : _lines)
          if (line.find(part) != std::string::npos)
            return true;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } while (Clock::now() < end);
    return false;
  }

private:
  std::mutex _mutex;
  std::vector<std::string> _lines;
};

std::string outputOf(const PhGraphRunInfo &run, const char *name) {
  return phValueText(phValueAt(run.output, name).value_or(PhVariant()));
}

std::string textOf(const PhGraphNode *node, const char *output) {
  return phValueText(node->findOutput(output)->value());
}

uint64_t pulses(const PhGraphNode *node, const char *output) {
  return node->findOutput(output)->revision();
}

const PhGraphRunStep *stepOf(const std::vector<PhGraphRunStep> &steps,
                             const PhGraphNode *node,
                             const std::string &item = {}) {
  const auto it = std::ranges::find_if(steps, [&](const PhGraphRunStep &step) {
    return step.nodeId == node->id() && step.item == item;
  });
  return it == steps.end() ? nullptr : &*it;
}

} // namespace

// ---------------------------------------------------------------- For Each

TEST_F(PhForEachTest, EveryItemIsDoneAndTheResultsAreInOrder) {
  PhGraphScene scene;
  const Lists lists = makeLists(scene, false);
  for (const int parallel : {1, 2, 8}) {
    lists.each->setParallel(parallel);
    const auto run = runOnce(runServer(), scene, lists.input, kNormal);
    EXPECT_EQ(run.state, PhGraphRunState::Succeeded) << run.error;
    EXPECT_EQ(outputOf(run, "kept"),
              R"([{"name":"A","total":300},{"name":"B","total":40},)"
              R"({"name":"C","total":500}])");
    EXPECT_EQ(outputOf(run, "count"), "3");
  }
}

TEST_F(PhForEachTest, OnlyWhatReachesKeepIsKept) {
  PhGraphScene scene;
  const Lists lists = makeLists(scene, true);
  const auto run = runOnce(runServer(), scene, lists.input, kNormal);
  EXPECT_EQ(outputOf(run, "kept"),
            R"([{"name":"A","total":300},{"name":"C","total":500}])")
      << run.error;
  EXPECT_EQ(outputOf(run, "count"), "2");
}

// n8n ends a run without a word at an empty list; what comes after has to run.
TEST_F(PhForEachTest, AnEmptyListIsDoneToo) {
  PhGraphScene scene;
  const Lists lists = makeLists(scene, true);
  const auto run = runOnce(runServer(), scene, lists.input, R"({"items":[]})");
  EXPECT_EQ(run.state, PhGraphRunState::Succeeded) << run.error;
  EXPECT_EQ(outputOf(run, "kept"), "[]");
  EXPECT_EQ(outputOf(run, "count"), "0");
}

TEST_F(PhForEachTest, AnItemThatFailsStopsOrIsMarkedOrIsDropped) {
  PhGraphScene scene;
  const Lists lists = makeLists(scene, false);
  auto run = runOnce(runServer(), scene, lists.input, kBad);
  EXPECT_EQ(run.state, PhGraphRunState::Failed);
  EXPECT_EQ(run.nodeId, lists.each->id());
  EXPECT_EQ(run.error, "item 2: Total: no price for B");

  lists.each->setOnError(PhForEachOnError::KeepError);
  run = runOnce(runServer(), scene, lists.input, kBad);
  EXPECT_EQ(run.state, PhGraphRunState::Succeeded) << run.error;
  EXPECT_EQ(outputOf(run, "kept"),
            R"([{"name":"A","total":300},{"error":"Total: no price for B"},)"
            R"({"name":"C","total":500}])");
  EXPECT_EQ(outputOf(run, "failedCount"), "1");

  lists.each->setOnError(PhForEachOnError::Drop);
  run = runOnce(runServer(), scene, lists.input, kBad);
  EXPECT_EQ(outputOf(run, "kept"),
            R"([{"name":"A","total":300},{"name":"C","total":500}])");
  EXPECT_EQ(outputOf(run, "count"), "2");
  EXPECT_EQ(outputOf(run, "failedCount"), "1");
}

TEST_F(PhForEachTest, WhatIsNotAListFailsOutLoud) {
  PhGraphScene scene;
  const Lists lists = makeLists(scene, false);
  for (const char *input : {R"({"items":7})", R"({"items":{"a":1}})",
                            R"({"items":"words"})", "{}"}) {
    const auto run = runOnce(runServer(), scene, lists.input, input);
    EXPECT_EQ(run.state, PhGraphRunState::Failed) << input;
    EXPECT_NE(run.error.find("items"), std::string::npos) << run.error;
  }
  // Text that is a list is one.
  const auto run = runOnce(runServer(), scene, lists.input,
                           R"({"items":"[{\"name\":\"A\",\"price\":1,)"
                           R"(\"qty\":2}]"})");
  EXPECT_EQ(outputOf(run, "kept"), R"([{"name":"A","total":2}])") << run.error;
}

TEST_F(PhForEachTest, NoMoreThanItIsToldGoOnAtOnce) {
  PhGraphScene scene;
  const Lists lists = makeLists(scene, false);
  lists.each->addSlot(PhGraphPortDirection::Input, "ms", "number");
  wireIn(lists.each, lists.each->inputAnchor(), "ms", lists.total, "ms");
  lists.each->findInput("ms")->setValue(PhVariant(20.0));
  for (const int parallel : {1, 3}) {
    lists.each->setParallel(parallel);
    PhTotalNode::most = 0;
    const auto run = runOnce(runServer(), scene, lists.input, kNormal);
    EXPECT_EQ(outputOf(run, "count"), "3") << run.error;
    EXPECT_EQ(PhTotalNode::most, parallel);
    EXPECT_EQ(PhTotalNode::atWork, 0);
  }
}

// More than fit in a step, and quick ones: they do not take a step each.
TEST_F(PhForEachTest, AThousandItemsDoNotWaitForEachOther) {
  PhGraphScene scene;
  const Lists lists = makeLists(scene, false);
  std::string items;
  for (int i = 0; i < 1000; ++i)
    items += (i ? "," : "") + std::string(R"({"name":"x","price":1,"qty":)") +
             std::to_string(i) + "}";
  const auto run =
      runOnce(runServer(), scene, lists.input, R"({"items":[)" + items + "]}");
  EXPECT_EQ(outputOf(run, "count"), "1000") << run.error;
  EXPECT_EQ(phValueAt(run.output, "kept[999].total")->toReal(), 999.0);
  RecordProperty("milliseconds", static_cast<int>(run.duration * 1000));
  // Of so many, the first ones are kept to be looked into.
  EXPECT_LT(runServer().getSteps(run.id).size(), 200u);
}

TEST_F(PhForEachTest, OneInAnotherAndInputsTheSameForAll) {
  PhGraphScene scene;
  scene.setExecution(PhGraphExecution::OneShot);
  auto *input = add<PhGraphInputNode>(scene);
  input->setParameters({"rows (json)", "unit (text)"});
  auto *output = add<PhGraphOutputNode>(scene);
  auto *rows = add<PhForEachNode>(scene);
  auto *cells = addIn<PhForEachNode>(rows);
  auto *format = addIn<PhFormatTextNode>(cells);
  format->setFormat("{{row}}.{{index}}={{cell}}{{unit}}");
  rows->addSlot(PhGraphPortDirection::Input, "unit", "string");
  cells->addSlot(PhGraphPortDirection::Input, "unit", "string");
  cells->addSlot(PhGraphPortDirection::Input, "row", "number");
  cells->addSlot(PhGraphPortDirection::Output, "cellNumbers", "number");
  wire(scene, input, "started", rows, "start");
  wire(scene, input, "rows", rows, "items");
  wire(scene, input, "unit", rows, "unit");
  wire(scene, rows, "results", output, "result");
  wire(scene, rows, "done", output, "finish");
  wireIn(rows, rows->inputAnchor(), "each", cells, "start");
  wireIn(rows, rows->inputAnchor(), "item", cells, "items");
  wireIn(rows, rows->inputAnchor(), "index", cells, "row");
  wireIn(rows, rows->inputAnchor(), "unit", cells, "unit");
  wireIn(rows, cells, "results", rows->outputAnchor(), "result");
  wireIn(cells, cells->inputAnchor(), "item", format, "cell");
  wireIn(cells, cells->inputAnchor(), "index", format, "index");
  wireIn(cells, cells->inputAnchor(), "row", format, "row");
  wireIn(cells, cells->inputAnchor(), "unit", format, "unit");
  wireIn(cells, format, "text", cells->outputAnchor(), "result");
  wireIn(cells, cells->inputAnchor(), "index", cells->outputAnchor(),
         "cellNumbers");

  // From its file, for what a saved one keeps.
  PhGraphScene loaded;
  ASSERT_TRUE(loaded.graph().loadArchiveText(scene.graph().dumpArchive()));
  const auto run =
      runOnce(runServer(), loaded, loaded.graph().findNode(input->id()),
              R"({"rows":[["a","b"],[],["c"]],"unit":"m"})");
  EXPECT_EQ(outputOf(run, "result"), R"([["0.0=am","0.1=bm"],[],["2.0=cm"]])")
      << run.error;

  const auto steps = runServer().getSteps(run.id);
  const auto *step = stepOf(steps, format, "2/0");
  ASSERT_NE(step, nullptr);
  EXPECT_EQ(phValueText(phValueAt(step->outputs, "text").value()), "2.0=cm");
}

// In a graph that goes on, it goes on beside it.
TEST_F(PhForEachTest, AGraphThatGoesOnDoesNotWaitForIt) {
  PhGraphScene scene;
  auto *each = add<PhForEachNode>(scene);
  auto *total = addIn<PhTotalNode>(each);
  total->findInput("ms")->setValue(PhVariant(15.0));
  wireIn(each, each->inputAnchor(), "each", total, "in");
  wireIn(each, each->inputAnchor(), "item", total, "item");
  wireIn(each, total, "line", each->outputAnchor(), "result");
  each->findInput("items")->setValue(phValueAt(json(kNormal), "items").value());
  scene.load();
  scene.start();
  EXPECT_FALSE(total->isStarted());
  scene.update(0.01);
  EXPECT_FALSE(each->isGoing());

  scene.graph().processNode(each); // its button
  const auto before = Clock::now();
  scene.update(0.01);
  EXPECT_LT(Clock::now() - before, std::chrono::milliseconds(12));
  EXPECT_TRUE(each->isGoing());
  EXPECT_EQ(each->total(), 3);
  // Started again meanwhile, that waits for its turn.
  each->findInput("start")->receivePulse();
  ASSERT_TRUE(eventually([&] {
    scene.update(0.01);
    return pulses(each, "done") == 2;
  }));
  EXPECT_EQ(
      phValueAt(each->findOutput("results")->value(), "[2].total")->toReal(),
      500.0);
  // What the last one had is there to be seen.
  EXPECT_EQ(textOf(total, "line"), R"({"name":"C","total":500})");
  scene.stop();
}

TEST_F(PhForEachTest, StoppingTheGraphEndsIt) {
  PhGraphScene scene;
  auto *each = add<PhForEachNode>(scene);
  auto *delay = addIn<PhDelayNode>(each);
  delay->setDelaySeconds(60.0);
  wireIn(each, each->inputAnchor(), "each", delay, "in");
  each->findInput("items")->setValue(json("[1,2,3]"));
  scene.load();
  scene.start();
  scene.graph().processNode(each);
  scene.update(0.01);
  ASSERT_TRUE(each->isGoing());
  const auto before = Clock::now();
  scene.stop();
  EXPECT_FALSE(each->isGoing());
  EXPECT_LT(Clock::now() - before, std::chrono::seconds(1));
  EXPECT_EQ(pulses(each, "done") + pulses(each, "failed"), 0u);

  // And a run that is asked to end.
  scene.setExecution(PhGraphExecution::OneShot);
  auto *input = add<PhGraphInputNode>(scene);
  wire(scene, input, "started", each, "start");
  const std::string id = runServer().startGraph(scene.graph(), *input);
  ASSERT_TRUE(eventually([&] {
    return runServer().getRun(id).state == PhGraphRunState::Running;
  }));
  EXPECT_TRUE(runServer().stop(id));
  ASSERT_TRUE(eventually([&] { return runServer().getRun(id).isOver(); }));
  EXPECT_EQ(runServer().getRun(id).state, PhGraphRunState::Stopped);
}

// A Graph an item has going puts things in order before the For Each is over.
TEST_F(PhForEachTest, AGraphInAnItemCleansUpFirst) {
  PhGraphScene inner;
  auto *input = add<PhGraphInputNode>(inner);
  auto *work = add<PhDelayNode>(inner);
  work->setDelaySeconds(60.0);
  auto *tidy = add<PhDelayNode>(inner);
  tidy->setDelaySeconds(0.03);
  auto *tidied = add<PhTidiedNode>(inner);
  wire(inner, input, "started", work, "in");
  wire(inner, input, "stopping", tidy, "in");
  wire(inner, tidy, "out", tidied, "in");
  const std::string path = save("Work", inner);

  PhGraphScene scene;
  auto *each = add<PhForEachNode>(scene);
  each->setParallel(2);
  auto *part = addIn<PhGraphPartNode>(each);
  part->setAsset(path);
  wireIn(each, each->inputAnchor(), "each", part, "start");
  each->findInput("items")->setValue(json("[1,2,3]"));
  scene.load();
  scene.start();
  scene.graph().processNode(each);
  for (int i = 0; i < 3; ++i)
    scene.update(0.01);
  ASSERT_TRUE(each->isGoing());
  PhTidiedNode::times = 0;
  scene.stop();
  EXPECT_FALSE(each->isGoing());
  EXPECT_EQ(PhTidiedNode::times, 2);
}

TEST_F(PhForEachTest, WhatNeverEndsHasNoPlaceInIt) {
  PhGraphScene scene;
  const Lists lists = makeLists(scene, false);
  EXPECT_EQ(lists.each->status().severity, PhSeverity::Ok);
  addIn<PhTickNode>(lists.each);
  EXPECT_EQ(lists.each->status().severity, PhSeverity::Error);
  const auto run = runOnce(runServer(), scene, lists.input, kNormal);
  EXPECT_EQ(run.state, PhGraphRunState::Failed);
  EXPECT_NE(run.error.find("Tick"), std::string::npos) << run.error;
}

TEST_F(PhForEachTest, AGroupThatWasTriedOnOneIsTurnedIntoIt) {
  PhGraphScene scene;
  scene.setExecution(PhGraphExecution::OneShot);
  auto *input = add<PhGraphInputNode>(scene);
  input->setParameters({"items (json)"});
  auto *total = add<PhTotalNode>(scene);
  auto *output = add<PhGraphOutputNode>(scene);
  wire(scene, input, "started", total, "in");
  wire(scene, input, "items", total, "item");
  wire(scene, total, "line", output, "result");
  wire(scene, total, "done", output, "finish");

  PhGroupNodesCommand group(&scene.graph(), "", {total->id()});
  group.execute();
  auto *made = dynamic_cast<PhContainerNode *>(total->parent());
  ASSERT_NE(made, nullptr);
  for (auto *wire : made->container().connections())
    wire->setPoints({{30, 40}});
  const std::string before = scene.graph().dumpArchive();

  PhTurnIntoForEachCommand turn(made);
  ASSERT_EQ(turn.whyNot(), "");
  turn.execute();
  auto *each = dynamic_cast<PhForEachNode *>(turn.replacement());
  ASSERT_NE(each, nullptr);
  ASSERT_FALSE(each->container().connections().empty());
  for (const auto *wire : each->container().connections())
    EXPECT_EQ(wire->points().size(), 1u) << "drawn as it was";
  auto run = runOnce(runServer(), scene, input, kNormal);
  EXPECT_EQ(outputOf(run, "result"),
            R"([{"name":"A","total":300},{"name":"B","total":40},)"
            R"({"name":"C","total":500}])")
      << run.error;
  EXPECT_NE(PhTurnIntoForEachCommand(each).whyNot(), "");
  EXPECT_NE(PhUngroupNodesCommand(&scene.graph(), "", each->id()).whyNot(), "");

  turn.undo();
  EXPECT_EQ(scene.graph().dumpArchive(), before);
  turn.execute();
  run = runOnce(runServer(), scene, input, kNormal);
  EXPECT_EQ(run.state, PhGraphRunState::Succeeded) << run.error;
}

// The same copy of a group makes a graph of it: its wires come along.
TEST_F(PhForEachTest, AGroupMadeAGraphKeepsItsWires) {
  PhGraphScene scene;
  auto *a = add<PhFormatTextNode>(scene);
  auto *b = add<PhFormatTextNode>(scene);
  a->setFormat("a");
  b->setFormat("{{a}}b");
  wire(scene, a, "text", b, "a");
  PhGroupNodesCommand group(&scene.graph(), "", {a->id(), b->id()});
  scene.graph().connections().front()->setPoints({{30, 40}});
  group.execute();
  PhGraphScene graph;
  ASSERT_TRUE(graph.loadArchive(phExtractGraph(*group.group())));
  ASSERT_EQ(graph.graph().rootContainer().connections().size(), 1u);
  EXPECT_EQ(graph.graph().connections().front()->points().size(), 1u);
}

// ---------------------------------------------------------- Wait All, Fail

TEST_F(PhForEachTest, WaitAllGoesOnOnceAllCame) {
  PhGraphScene scene;
  scene.setExecution(PhGraphExecution::OneShot);
  auto *input = add<PhGraphInputNode>(scene);
  input->setParameters({"isBoth (bool)"});
  auto *delay = add<PhDelayNode>(scene);
  delay->setDelaySeconds(0.02);
  auto *isBoth = add<PhIfNode>(scene);
  auto *wait = add<PhWaitAllNode>(scene);
  wait->setBranches(3); // one is not wired, and not waited for
  auto *output = add<PhGraphOutputNode>(scene);
  wire(scene, input, "started", delay, "in");
  wire(scene, input, "started", isBoth, "in");
  wire(scene, input, "isBoth", isBoth, "condition");
  wire(scene, delay, "out", wait, "in1");
  wire(scene, isBoth, "true", wait, "in3");
  wire(scene, wait, "done", output, "finish");

  auto run = runOnce(runServer(), scene, input, R"({"isBoth":true})");
  EXPECT_EQ(run.state, PhGraphRunState::Succeeded) << run.error;
  run = runOnce(runServer(), scene, input, R"({"isBoth":false})");
  EXPECT_EQ(run.state, PhGraphRunState::NoOutput);
  EXPECT_EQ(run.error, "\"Wait All\" waits for in3 (If: true)");

  // Its pins keep their wires as it is loaded.
  PhGraphScene loaded;
  ASSERT_TRUE(loaded.graph().loadArchiveText(scene.graph().dumpArchive()));
  EXPECT_EQ(loaded.graph().findNode(wait->id())->inputs().size(), 3u);
  wait->setBranches(2);
  EXPECT_EQ(wait->inputs().size(), 2u);
}

TEST_F(PhForEachTest, FailSaysWhy) {
  PhGraphScene scene;
  scene.setExecution(PhGraphExecution::OneShot);
  auto *input = add<PhGraphInputNode>(scene);
  input->setParameters({"name (text)"});
  auto *fail = add<PhFailNode>(scene);
  fail->setMessage("{{name}} is not here");
  wire(scene, input, "started", fail, "in");
  wire(scene, input, "name", fail, "name");
  auto log = std::make_shared<LockedSink>();
  PhLog::addSink(log);
  const auto run = runOnce(runServer(), scene, input, R"({"name":"Ada"})");
  EXPECT_EQ(run.state, PhGraphRunState::Failed);
  EXPECT_EQ(run.error, "Ada is not here");
  EXPECT_EQ(run.nodeId, fail->id());
  // The log names the run, which is what its record is looked up by.
  EXPECT_TRUE(log->waitFor("(run " + run.id + "): Ada is not here"));
}

// ----------------------------------------------------------------- History

TEST_F(PhForEachTest, ARunIsThereToBeLookedInto) {
  PhGraphScene scene;
  const Lists lists = makeLists(scene, false);
  lists.each->setOnError(PhForEachOnError::Drop);
  const uint64_t before = runServer().revision();
  const auto run = runOnce(runServer(), scene, lists.input, kBad);
  EXPECT_GT(runServer().revision(), before);
  EXPECT_EQ(run.graphId, scene.graph().id());
  const auto steps = runServer().getSteps(run.id);

  const auto *each = stepOf(steps, lists.each);
  ASSERT_NE(each, nullptr);
  EXPECT_EQ(each->state, PhGraphRunState::Succeeded);
  EXPECT_EQ(each->runs, 1);
  EXPECT_EQ(each->fired, std::vector<std::string>{"done"});
  EXPECT_EQ(phValueAt(each->inputs, "items[0].name")->toString(), "A");
  EXPECT_EQ(phValueAt(each->outputs, "count")->toInteger(), 2);

  const auto *good = stepOf(steps, lists.total, "0");
  ASSERT_NE(good, nullptr);
  EXPECT_EQ(phValueAt(good->outputs, "line.total")->toReal(), 300.0);
  const auto *bad = stepOf(steps, lists.total, "1");
  ASSERT_NE(bad, nullptr);
  EXPECT_EQ(bad->state, PhGraphRunState::Failed);
  EXPECT_EQ(bad->error, "no price for B");
  EXPECT_GE(bad->startedAt, good->startedAt);
  const auto *output = stepOf(steps, lists.output);
  ASSERT_NE(output, nullptr);
  EXPECT_TRUE(std::ranges::all_of(
      steps, [](const auto &step) { return step.startedAt >= 0.0; }));
}

TEST_F(PhForEachTest, AStoppedRunSaysWhatWasAtWork) {
  PhGraphScene scene;
  const Lists lists = makeLists(scene, false);
  lists.total->findInput("ms")->setValue(PhVariant(60000.0));
  const std::string id =
      runServer().startGraph(scene.graph(), *lists.input, json(kNormal));
  ASSERT_TRUE(eventually(
      [&] { return stepOf(runServer().getSteps(id), lists.each) != nullptr; }));
  const auto going = runServer().getRun(id);
  EXPECT_EQ(going.state, PhGraphRunState::Running);
  EXPECT_GT(going.startedAt, 0.0);
  EXPECT_EQ(stepOf(runServer().getSteps(id), lists.each)->state,
            PhGraphRunState::Running);
  runServer().stop(id);
  ASSERT_TRUE(eventually([&] { return runServer().getRun(id).isOver(); }));
  EXPECT_EQ(stepOf(runServer().getSteps(id), lists.each)->state,
            PhGraphRunState::Stopped);
}

TEST_F(PhForEachTest, TriggerStartsAGraphThatGoesOn) {
  PhGraphScene scene;
  const Lists lists = makeLists(scene, false);
  scene.setExecution(PhGraphExecution::Continuous);
  lists.input->setSample(kNormal);
  scene.start();
  scene.graph().processNode(lists.input);
  for (int i = 0; i < 20; ++i)
    scene.graph().process();
  EXPECT_EQ(textOf(lists.each, "count"), "3");
  scene.stop();
}

// A part started in a run is of that run: it has none of its own.
TEST_F(PhForEachTest, APartInARunIsOfThatRun) {
  PhGraphScene inner;
  const Lists lists = makeLists(inner, false);
  const std::string path = save("Lists", inner);

  PhGraphScene outer;
  outer.setExecution(PhGraphExecution::OneShot);
  auto *input = add<PhGraphInputNode>(outer);
  input->setParameters({"items (json)"});
  auto *call = addPart(outer, path);
  auto *output = add<PhGraphOutputNode>(outer);
  wire(outer, input, "started", call, "start");
  wire(outer, input, "items", call, "items");
  wire(outer, call, "count", output, "result");
  wire(outer, call, "done", output, "finish");
  const std::string id =
      runServer().startGraph(outer.graph(), *input, json(kNormal));
  ASSERT_TRUE(eventually([&] { return runServer().getRun(id).isOver(); }));
  EXPECT_EQ(outputOf(runServer().getRun(id), "result"), "3")
      << runServer().getRun(id).error;

  (void)lists;
  EXPECT_TRUE(runServer().getRuns(path).empty());
  EXPECT_EQ(runServer().getRuns(outer.graph().id()).size(), 1u);
}

TEST_F(PhForEachTest, OnlyTheLastFewAreKeptAndLargeValuesAreCut) {
  PhGraphScene scene;
  scene.setExecution(PhGraphExecution::OneShot);
  auto *input = add<PhGraphInputNode>(scene);
  input->setParameters({"text (text)"});
  auto *output = add<PhGraphOutputNode>(scene);
  wire(scene, input, "started", output, "finish");
  wire(scene, input, "text", output, "result");
  const auto first = runOnce(runServer(), scene, input,
                             R"({"text":")" + std::string(100000, 'x') + "\"}");
  const auto steps = runServer().getSteps(first.id);
  const auto *step = stepOf(steps, output);
  ASSERT_NE(step, nullptr);
  const std::string kept = phValueAt(step->inputs, "result")->toString();
  EXPECT_LT(kept.size(), 20000u);
  EXPECT_NE(kept.find("100000 bytes"), std::string::npos);
  EXPECT_EQ(outputOf(first, "result").size(), 100000u);

  for (int i = 0; i < 50; ++i)
    runOnce(runServer(), scene, input, R"({"text":"a"})");
  EXPECT_TRUE(runServer().getSteps(first.id).empty());
  // Whoever started it can still ask how it went.
  EXPECT_EQ(runServer().getRun(first.id).state, PhGraphRunState::Succeeded);
}
