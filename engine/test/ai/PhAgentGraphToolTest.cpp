// Graphs of the project as tools of an Agent.

#include "ai/PhAiProvider.hpp"
#include "ai/PhAiTypes.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphValue.hpp"
#include "scene/graph/nodes/ai/PhAgentGraphToolNode.hpp"
#include "scene/graph/nodes/ai/PhAgentNode.hpp"
#include "scene/graph/nodes/ai/PhChatModelNode.hpp"
#include "scene/graph/nodes/graph/PhGraphInputNode.hpp"
#include "scene/graph/nodes/graph/PhGraphOutputNode.hpp"
#include "scene/graph/nodes/math/PhMathNode.hpp"
#include "scene/graph/nodes/time/PhDelayNode.hpp"

#include <mutex>
#include <vector>

#include "../PhTestProviders.hpp"
#include "../scene/PhGraphAssetsTest.hpp"

namespace {

// Calls `tool` with `args`, then says what it was answered.
class CallingProvider : public PhAiProvider {
public:
  std::string tool;
  PhArchive args;
  std::mutex mutex;
  std::vector<PhAiToolSpec> offered;
  std::string answer;

  std::string name() const override { return "calling"; }
  bool supportsTools() const override { return true; }
  bool supportsVision() const override { return false; }
  PhAiResponse complete(const PhAiRequest &request) override {
    std::lock_guard lock(mutex);
    offered = request.tools;
    PhAiResponse reply;
    reply.ok = true;
    reply.message.role = PhAiRole::Assistant;
    for (const auto &message : request.messages)
      if (message.role == PhAiRole::Tool)
        reply.message.content = answer = message.content;
    if (reply.message.content.empty())
      reply.message.toolCalls = PhArchive::array({PhArchive::object(
          {{"id", "1"}, {"name", tool}, {"arguments", args}})});
    return reply;
  }
  std::string answered() {
    std::lock_guard lock(mutex);
    return answer;
  }
};

class CallingModelNode : public PhProviderChatModelNode {
public:
  CallingModelNode() : PhProviderChatModelNode("calling") {}
};

class PhAgentGraphToolTest : public PhGraphAssetsTest {
protected:
  void SetUp() override {
    PhGraphAssetsTest::SetUp();
    providers.add(provider);
    agent = add<PhAgentNode>(scene);
    agent->setToolAccess(PhAgentToolAccess::None);
    wire(scene, add<CallingModelNode>(scene), "model", agent, "model");
    tool = add<PhAgentGraphToolNode>(scene);
    wire(scene, agent, "agent", tool, "agent");
  }
  void TearDown() override {
    scene.stop();
    scene.unload();
    PhGraphAssetsTest::TearDown();
  }

  // Ten times `speed`, after `seconds`.
  std::string saveTask(double seconds) {
    PhGraphScene graph;
    graph.setExecution(PhGraphExecution::Task);
    auto *input = add<PhGraphInputNode>(graph);
    input->setDescription("Drives to the dock.");
    input->setInputs({"speed (number): in m/s", "gear (number) = 1"});
    auto *work = add<PhDelayNode>(graph);
    work->setDelaySeconds(seconds);
    auto *times = add<PhMathNode>(graph);
    times->setOperation(PhMathNode::Operation::Multiply);
    times->findInput("b")->setValue(PhVariant(10.0));
    auto *output = add<PhGraphOutputNode>(graph);
    output->setOutputs({"motor (number): what the motor was given"});
    wire(graph, input, "speed", times, "a");
    wire(graph, times, "out", output, "motor");
    wire(graph, input, "started", work, "in");
    wire(graph, work, "out", output, "finish");
    return save("Go To Dock", graph);
  }
  void ask() {
    scene.load();
    scene.start();
    scene.update(0.01);
    agent->findInput("trigger")->receivePulse();
  }
  bool until(const std::function<bool()> &done) {
    return eventually([&] {
      scene.update(0.001);
      return done();
    });
  }

  PhTestProviders providers;
  std::shared_ptr<CallingProvider> provider =
      std::make_shared<CallingProvider>();
  PhGraphScene scene;
  PhAgentNode *agent = nullptr;
  PhAgentGraphToolNode *tool = nullptr;
};

} // namespace

TEST_F(PhAgentGraphToolTest, AnAgentRunsATaskAndIsAnsweredWithItsOutputs) {
  EXPECT_EQ(tool->status().severity, PhSeverity::Info);
  tool->setAsset(saveTask(0.05));
  EXPECT_EQ(tool->status().severity, PhSeverity::Ok) << tool->status().message;
  EXPECT_EQ(tool->getName(), "Go To Dock");
  const auto described = tool->tool({});
  ASSERT_TRUE(described);
  provider->tool = described->name;
  provider->args = PhArchive::object({{"speed", 3.0}});
  ask();
  ASSERT_TRUE(until([&] { return !provider->answered().empty(); }));
  EXPECT_NE(provider->answered().find("30"), std::string::npos)
      << provider->answered();

  ASSERT_EQ(provider->offered.size(), 1u);
  const PhAiToolSpec &offered = provider->offered[0];
  EXPECT_EQ(offered.name, described->name);
  EXPECT_NE(offered.description.find("Drives to the dock."), std::string::npos);
  EXPECT_NE(offered.description.find("what the motor was given"),
            std::string::npos);
  const std::string schema = offered.inputSchema.toJson();
  EXPECT_NE(schema.find("in m/s"), std::string::npos) << schema;
  // One with a default may be left out.
  ASSERT_TRUE(offered.inputSchema.has("required")) << schema;
  EXPECT_EQ(offered.inputSchema["required"].size(), 1u) << schema;
}

TEST_F(PhAgentGraphToolTest, StoppingTheAgentEndsWhatItRuns) {
  tool->setAsset(saveTask(60.0));
  provider->tool = tool->tool({})->name;
  provider->args = PhArchive::object({{"speed", 3.0}});
  ask();
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  const auto began = std::chrono::steady_clock::now();
  scene.stop();
  scene.unload();
  EXPECT_LT(std::chrono::steady_clock::now() - began, std::chrono::seconds(5));
}

TEST_F(PhAgentGraphToolTest, OneThatNeverEndsIsNoTool) {
  PhGraphScene graph;
  add<PhGraphInputNode>(graph);
  tool->setAsset(save("Endless", graph));
  EXPECT_EQ(tool->status().severity, PhSeverity::Error);
  EXPECT_FALSE(tool->tool({}));

  // Nor does one go without a word of what it is for.
  PhGraphScene silent;
  silent.setExecution(PhGraphExecution::Task);
  add<PhGraphInputNode>(silent);
  tool->setAsset(save("Silent", silent));
  EXPECT_EQ(tool->status().severity, PhSeverity::Warning);
}
