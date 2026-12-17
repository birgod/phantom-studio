// A run of a workflow again from one of its nodes, the others giving what
// they gave in the run it is from.

#include "graph/PhGraphValue.hpp"
#include "graph/nodes/graph/PhGraphInputNode.hpp"
#include "graph/nodes/graph/PhGraphOutputNode.hpp"
#include "graph/nodes/text/PhFormatTextNode.hpp"
#include "reflection/PhReflection.hpp"
#include "PhGraphAssetsTest.hpp"

#include <algorithm>
#include <chrono>
#include <string>
#include <vector>

namespace {

using PhRunFromNodeTest = PhGraphAssetsTest;
using Clock = std::chrono::steady_clock;

// What is not to be run again for nothing: a model, a request.
class PhCostlyNode : public PhGraphNode {
public:
  PhCostlyNode() {
    setName("Costly");
    setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
    addExecInput("in");
    addInput("text", "string");
    addOutput("result", "string");
    addOutput("data", "json");
    addExecOutput("done");
  }
  static inline int times = 0;
  void process() override {
    ++times;
    const std::string text = findInput("text")->value().toString();
    findOutput("result")->setValue(PhVariant(text + "!"));
    findOutput("data")->setValue(
        phValueFromJson(R"({"length":)" + std::to_string(text.size()) + "}")
            .value_or(PhVariant()));
    trigger("done");
  }
};

// The node being worked on.
class PhSuffixNode : public PhGraphNode {
public:
  PhSuffixNode() {
    setName("Suffix");
    setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
    addExecInput("in");
    addInput("value", "string");
    addOutput("out", "string");
    addExecOutput("done");
  }
  const std::string &suffix() const { return _suffix; }
  void setSuffix(const std::string &suffix) { _suffix = suffix; }
  void process() override {
    findOutput("out")->setValue(
        PhVariant(findInput("value")->value().toString() + _suffix));
    trigger("done");
  }

private:
  std::string _suffix = "-x";
};

PH_REGISTRATION {
  PhType<PhCostlyNode>("TestCostlyNode")
      .constructor<>()
      .base_class<PhGraphNode>();
  PhType<PhSuffixNode>("TestSuffixNode")
      .constructor<>()
      .base_class<PhGraphNode>()
      .property("suffix", &PhSuffixNode::suffix, &PhSuffixNode::setSuffix);
}

struct Graph {
  PhGraphInputNode *input;
  PhCostlyNode *costly;
  PhSuffixNode *suffix;
  PhFormatTextNode *format;
};

// name -> Costly -> Suffix -> result; Costly's data -> Format -> length.
Graph makeGraph(PhGraphScene &scene) {
  scene.setName("Costly");
  scene.setExecution(PhGraphExecution::OneShot);
  Graph made{add<PhGraphInputNode>(scene), add<PhCostlyNode>(scene),
             add<PhSuffixNode>(scene), add<PhFormatTextNode>(scene)};
  auto *output = add<PhGraphOutputNode>(scene);
  made.input->setInputs({"name (text)"});
  output->setOutputs({"result", "length"});
  made.format->setFormat("{{data.length}}");
  wire(scene, made.input, "started", made.costly, "in");
  wire(scene, made.input, "name", made.costly, "text");
  wire(scene, made.costly, "done", made.suffix, "in");
  wire(scene, made.costly, "result", made.suffix, "value");
  wire(scene, made.costly, "data", made.format, "data");
  wire(scene, made.suffix, "out", output, "result");
  wire(scene, made.format, "text", output, "length");
  wire(scene, made.suffix, "done", output, "finish");
  return made;
}

PhGraphRunInfo waitFor(PhGraphRunServer &server, const std::string &id) {
  const auto end = Clock::now() + std::chrono::seconds(20);
  while (!server.getRun(id).isOver() && Clock::now() < end)
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  return server.getRun(id);
}

std::string outputOf(const PhGraphRunInfo &run, const char *name) {
  return phValueText(phValueAt(run.output, name).value_or(PhVariant()));
}

const PhGraphRunStep *stepOf(const std::vector<PhGraphRunStep> &steps,
                             const PhGraphNode *node) {
  const auto it =
      std::ranges::find(steps, node->getId(), &PhGraphRunStep::nodeId);
  return it != steps.end() ? &*it : nullptr;
}

} // namespace

TEST_F(PhRunFromNodeTest, TheOthersGiveWhatTheyGave) {
  PhGraphScene scene;
  const Graph graph = makeGraph(scene);
  PhCostlyNode::times = 0;
  const auto first = waitFor(
      workflows(),
      workflows().startGraph(scene.graph(), *graph.input,
                             phValueFromJson(R"({"name":"Ada"})").value()));
  ASSERT_EQ(first.state, PhGraphRunState::Succeeded) << first.error;
  EXPECT_EQ(outputOf(first, "result"), "Ada!-x");
  EXPECT_EQ(PhCostlyNode::times, 1);

  // An edit to the node, tried without the costly one running again.
  graph.suffix->setSuffix("-y");
  const auto again =
      waitFor(workflows(), workflows().rerunGraph(scene.graph(), first.id,
                                                  graph.suffix->getId()));
  ASSERT_EQ(again.state, PhGraphRunState::Succeeded) << again.error;
  EXPECT_EQ(outputOf(again, "result"), "Ada!-y");
  // What a node worked out from what the costly one gave is there too.
  EXPECT_EQ(outputOf(again, "length"), "3");
  EXPECT_EQ(PhCostlyNode::times, 1);
  EXPECT_EQ(phValueText(*phValueAt(again.input, "name")), "Ada");

  // The record shows the costly node with what it gave, and no runs.
  const auto steps = workflows().getSteps(again.id);
  const auto *costly = stepOf(steps, graph.costly);
  ASSERT_NE(costly, nullptr);
  EXPECT_EQ(costly->runs, 0);
  EXPECT_EQ(phValueText(*phValueAt(costly->outputs, "result")), "Ada!");
  const auto *suffix = stepOf(steps, graph.suffix);
  ASSERT_NE(suffix, nullptr);
  EXPECT_EQ(suffix->runs, 1);

  // From a run that was itself run from a node, and from the start.
  const auto fromCostly =
      waitFor(workflows(), workflows().rerunGraph(scene.graph(), again.id,
                                                  graph.costly->getId()));
  EXPECT_EQ(outputOf(fromCostly, "result"), "Ada!-y") << fromCostly.error;
  EXPECT_EQ(PhCostlyNode::times, 2);
  const auto whole =
      waitFor(workflows(), workflows().rerunGraph(scene.graph(), first.id, ""));
  EXPECT_EQ(outputOf(whole, "result"), "Ada!-y") << whole.error;
  EXPECT_EQ(PhCostlyNode::times, 3);
}

// The record cuts long values short; what a run starts from is whole.
TEST_F(PhRunFromNodeTest, LongValuesAreKeptWhole) {
  PhGraphScene scene;
  const Graph graph = makeGraph(scene);
  const std::string name(40000, 'a');
  auto event = std::make_shared<std::map<std::string, PhVariant>>();
  (*event)["name"] = PhVariant(name);
  const auto first =
      waitFor(workflows(), workflows().startGraph(scene.graph(), *graph.input,
                                                  PhVariant(std::move(event))));
  ASSERT_EQ(first.state, PhGraphRunState::Succeeded) << first.error;
  const auto again =
      waitFor(workflows(), workflows().rerunGraph(scene.graph(), first.id,
                                                  graph.suffix->getId()));
  EXPECT_EQ(outputOf(again, "result"), name + "!-x") << again.error;
}

TEST_F(PhRunFromNodeTest, SaysWhyNot) {
  PhGraphScene scene;
  const Graph graph = makeGraph(scene);
  const auto first = waitFor(
      workflows(),
      workflows().startGraph(scene.graph(), *graph.input,
                             phValueFromJson(R"({"name":"Ada"})").value()));
  ASSERT_EQ(first.state, PhGraphRunState::Succeeded) << first.error;

  const auto why = [&](const PhGraphScene &of, const std::string &runId,
                       const std::string &nodeId) {
    const auto run =
        waitFor(workflows(), workflows().rerunGraph(of.graph(), runId, nodeId));
    EXPECT_EQ(run.state, PhGraphRunState::Failed);
    return run.error;
  };
  EXPECT_NE(why(scene, "nothing", graph.suffix->getId()).find("no such run"),
            std::string::npos);
  EXPECT_NE(why(scene, first.id, "nothing").find("no such node"),
            std::string::npos);
  EXPECT_NE(
      why(scene, first.id, graph.format->getId()).find("has no exec input"),
      std::string::npos);
  PhGraphScene other;
  makeGraph(other);
  EXPECT_NE(why(other, first.id, graph.suffix->getId()).find("another graph"),
            std::string::npos);
}

// By the graph's file, for whoever has no open graph: an assistant (MCP).
TEST_F(PhRunFromNodeTest, ByTheGraphsFile) {
  PhGraphScene scene;
  const Graph graph = makeGraph(scene);
  const std::string path = save("costly", scene);
  PhCostlyNode::times = 0;
  const std::string id =
      workflows().start(path, phValueFromJson(R"({"name":"Bo"})").value());
  ASSERT_TRUE(eventually([&] { return workflows().getRun(id).isOver(); }));
  ASSERT_EQ(workflows().getRun(id).state, PhGraphRunState::Succeeded)
      << workflows().getRun(id).error;

  graph.suffix->setSuffix("-z");
  save("costly", scene);
  const std::string again = workflows().rerun(id, graph.suffix->getId());
  ASSERT_TRUE(eventually([&] { return workflows().getRun(again).isOver(); }));
  const auto run = workflows().getRun(again);
  EXPECT_EQ(outputOf(run, "result"), "Bo!-z") << run.error;
  EXPECT_EQ(PhCostlyNode::times, 1);
}
