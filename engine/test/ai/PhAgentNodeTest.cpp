#include "graph/nodes/ai/PhAgentNode.hpp"

#include "PhEngine.hpp"
#include "ai/PhAiProvider.hpp"
#include "ai/PhAiServer.hpp"
#include "ai/PhAiTypes.hpp"
#include "ai/PhMcpServer.hpp"
#include "ai/PhToolCatalog.hpp"
#include "audio/PhAudioBuffer.hpp"
#include "audio/PhVoiceDetector.hpp"
#include "codec/PhCodecs.hpp"
#include "core/PhBase64.hpp"
#include "core/PhImage.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/nodes/ai/PhAgentActionNode.hpp"
#include "graph/nodes/ai/PhAgentLinks.hpp"
#include "graph/nodes/ai/PhAgentObservationNode.hpp"
#include "graph/nodes/ai/PhAgentToolNode.hpp"
#include "graph/nodes/ai/PhChatModelNode.hpp"
#include "graph/nodes/ai/PhConversationMemoryNode.hpp"
#include "graph/nodes/ai/PhMcpToolsNode.hpp"
#include "graph/nodes/ai/PhSpeechToTextNode.hpp"
#include "graph/nodes/ai/PhTranscriberNode.hpp"
#include "graph/nodes/audio/PhEnergyDetectorNode.hpp"
#include "graph/nodes/audio/PhVoiceActivityNode.hpp"
#include "graph/nodes/audio/PhVoiceDetectorNode.hpp"
#include "reflection/PhVariant.hpp"
#include "resource/ai/PhMcpConnectionResource.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "PhTestProviders.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <numbers>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {
using Json = PhArchive;

// Answers each request with the next of its replies (the last repeats), and
// keeps what it was asked.
class ScriptedProvider : public PhAiProvider {
public:
  std::string providerName = "scripted";
  std::vector<std::function<PhAiResponse(const PhAiRequest &)>> replies;
  std::mutex mutex;
  std::vector<PhAiRequest> requests;

  bool vision = true;

  std::string name() const override { return providerName; }
  bool supportsTools() const override { return true; }
  bool supportsVision() const override { return vision; }
  PhAiResponse complete(const PhAiRequest &request) override {
    size_t index;
    {
      std::lock_guard lock(mutex);
      requests.push_back(request);
      index = std::min(requests.size(), replies.size()) - 1;
    }
    return replies[index](request);
  }
  std::vector<PhAiRequest> asked() {
    std::lock_guard lock(mutex);
    return requests;
  }
};

PhAiResponse say(const std::string &text) {
  PhAiResponse r;
  r.ok = true;
  r.message.role = PhAiRole::Assistant;
  r.message.content = text;
  return r;
}

PhAiResponse callTool(const std::string &name, const Json &args) {
  PhAiResponse r = say("");
  r.message.toolCalls = Json::array({Json::object(
      {{"id", "c-" + name}, {"name", name}, {"arguments", args}})});
  return r;
}

std::string lastUserText(const PhAiRequest &request) {
  for (auto it = request.messages.rbegin(); it != request.messages.rend(); ++it)
    if (it->role == PhAiRole::User)
      return it->content;
  return {};
}

const PhAiMessage *lastToolResult(const PhAiRequest &request) {
  for (auto it = request.messages.rbegin(); it != request.messages.rend(); ++it)
    if (it->role == PhAiRole::Tool)
      return &*it;
  return nullptr;
}

// Every picture a request carries, in its user messages and tool results.
size_t picturesIn(const PhAiRequest &request) {
  size_t count = 0;
  for (const auto &message : request.messages)
    count += message.images.size();
  return count;
}

// A camera frame, as a Camera Sensor node puts it on its pin.
PhVariant frame(int width, int height) {
  auto image = std::make_shared<PhImage>(width, height, PhImage::Format::RGBA8);
  return PhVariant(image);
}

// The size a picture was sent at.
std::pair<int, int> sentSize(const PhAiImage &picture) {
  const auto bytes = phBase64Decode(picture.base64);
  if (!bytes)
    return {0, 0};
  PhImage decoded;
  if (!PhDecodeImage(reinterpret_cast<const uint8_t *>(bytes->data()),
                     bytes->size(), decoded))
    return {0, 0};
  return {decoded.width(), decoded.height()};
}

// The scripted provider's model, as a plugin's model node gives it.
class ScriptedModelNode : public PhProviderChatModelNode {
public:
  ScriptedModelNode() : PhProviderChatModelNode("scripted") {}
};

bool offers(const PhAiRequest &request, const std::string &tool) {
  for (const auto &spec : request.tools)
    if (spec.name == tool)
      return true;
  return false;
}

// Pulses its output from its own process(), as a node does in the middle of the
// graph's step (fire() below hands a port its pulse from outside any step).
class PulseNode : public PhGraphNode {
public:
  bool due = false;
  PulseNode() { addExecOutput("out"); }
  void process() override {
    if (std::exchange(due, false))
      trigger("out");
  }
};

class AgentGraph : public ::testing::Test {
protected:
  std::shared_ptr<ScriptedProvider> provider =
      std::make_shared<ScriptedProvider>();
  PhGraphScene scene;
  PhAgentNode *agent = nullptr;
  ScriptedModelNode *model = nullptr;
  int edits = 0;

  void SetUp() override {
    auto &engine = PhEngine::instance();
    if (!engine.findSubsystem<PhAiServer>())
      engine.registerSubsystem(std::make_unique<PhAiServer>());
    if (!engine.findSubsystem<PhMcpServer>()) {
      engine.registerSubsystem(std::make_unique<PhMcpServer>());
      engine.getSubsystem<PhMcpServer>().initialize();
    }
    engine.getSubsystem<PhMcpServer>().catalog().add(
        {"mock_edit", "Edits something", Json::object({{"type", "object"}}),
         [this](const Json &) {
           ++edits;
           return Json::object({{"ok", true}});
         }});
    PhTestProviders::server().add(provider);
    agent = add<PhAgentNode>();
    model = add<ScriptedModelNode>();
    wire(model, "model", agent, "model");
  }

  void TearDown() override {
    scene.stop();
    auto &engine = PhEngine::instance();
    engine.getSubsystem<PhMcpServer>().catalog().remove("mock_edit");
    PhTestProviders::server().remove(PhAiProvider::kKind,
                                     provider->providerName);
  }

  std::vector<PhGraphNode *> nodes;
  std::map<const PhGraphPort *, uint64_t> baseline;

  template <typename T> T *add() {
    auto node = std::make_shared<T>();
    T *raw = node.get();
    scene.graph().addNode(std::move(node));
    nodes.push_back(raw);
    return raw;
  }

  // Starts the graph; pulses are counted from here.
  void startGraph() {
    scene.start();
    for (auto *node : nodes)
      for (const auto *port : node->outputs())
        baseline[port] = port->revision();
  }

  void wire(PhGraphNode *from, const std::string &out, PhGraphNode *to,
            const std::string &in) {
    ASSERT_TRUE(scene.graph().connectByPortNames(from, out, to, in))
        << out << " -> " << in;
  }

  PhVariant output(PhGraphNode *node, const std::string &name) {
    return node->findOutput(name)->value();
  }

  // Steps the graph until `done` holds (or a few seconds pass).
  bool runUntil(const std::function<bool()> &done) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
      scene.graph().process();
      if (done())
        return true;
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
  }

  // The same, stepping as a running scene does: its policies and wired pulses.
  bool updateUntil(const std::function<bool()> &done) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
      scene.update(0.016);
      if (done())
        return true;
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
  }

  void fire(const std::string &input = "trigger") {
    auto *port = agent->findInput(input);
    port->receivePulse();
  }

  // How many times an exec output fired. Not its value: a node that fires
  // with trigger() numbers its pulses with one counter for all its outputs.
  int64_t pulses(PhGraphNode *node, const std::string &name) {
    const PhGraphPort *port = node->findOutput(name);
    return int64_t(port->revision() - baseline[port]);
  }
};
} // namespace

TEST_F(AgentGraph, RunsOnTriggerAndSaysWhatItDid) {
  provider->replies = {[](const PhAiRequest &) { return say("agent done"); }};
  startGraph();
  agent->findInput("prompt")->setValue(PhVariant(std::string("set it up")));
  fire();
  ASSERT_TRUE(runUntil([&] { return pulses(agent, "done") == 1; }));
  EXPECT_EQ(output(agent, "response").toString(), "agent done");
  EXPECT_FALSE(output(agent, "failed").isValid());
  EXPECT_NE(lastUserText(provider->asked().front()).find("set it up"),
            std::string::npos);
}

TEST_F(AgentGraph, AFailedRunFiresFailedAndSaysWhy) {
  provider->replies = {[](const PhAiRequest &) {
    PhAiResponse r;
    r.errorMessage = "agent failed";
    return r;
  }};
  startGraph();
  fire();
  ASSERT_TRUE(runUntil([&] { return pulses(agent, "failed") == 1; }));
  EXPECT_EQ(output(agent, "error").toString(), "agent failed");
  EXPECT_EQ(pulses(agent, "done"), 0);
}

// The robot's loop in one run: what it observes goes into the turn, and what it
// decides comes out of the Action nodes at once.
TEST_F(AgentGraph, SeesItsObservationsAndDrivesItsActions) {
  auto *temperature = add<PhAgentObservationNode>();
  temperature->setName("temperature");
  temperature->setDescription("Room temperature in C");
  auto *fan = add<PhAgentActionNode>();
  fan->setName("fan");
  fan->setDescription("Fan speed, 0 to 1");
  auto *alarm = add<PhAgentActionNode>();
  alarm->setName("alarm");
  alarm->setValueType(PhAgentValueType::Pulse);
  wire(agent, "agent", temperature, "agent");
  wire(agent, "agent", fan, "agent");
  wire(agent, "agent", alarm, "agent");
  temperature->findInput("value")->setValue(PhVariant(31.5));

  provider->replies = {[](const PhAiRequest &) {
                         return callTool(
                             "set_outputs",
                             Json::object({{"fan", 0.8}, {"alarm", true}}));
                       },
                       [](const PhAiRequest &) { return say("cooling down"); }};
  agent->setToolAccess(PhAgentToolAccess::None);
  startGraph();
  fire();
  ASSERT_TRUE(runUntil([&] { return pulses(agent, "done") == 1; }));
  ASSERT_TRUE(runUntil([&] { return pulses(fan, "changed") >= 1; }));

  EXPECT_DOUBLE_EQ(output(fan, "value").toDouble(), 0.8);
  EXPECT_GE(pulses(alarm, "changed"), 1);

  const auto first = provider->asked().front();
  const std::string seen = lastUserText(first);
  EXPECT_NE(seen.find("temperature (Room temperature in C): 31.5"),
            std::string::npos)
      << seen;
  EXPECT_TRUE(offers(first, "set_outputs"));
  EXPECT_TRUE(offers(first, "read_observations"));
  EXPECT_FALSE(offers(first, "mock_edit")); // toolAccess None
  EXPECT_EQ(output(agent, "response").toString(), "cooling down");
}

// A piece of graph as a tool: the call comes out on the Agent Tool's ports, the
// graph runs, and the Tool Result's answer is what the model is handed back.
TEST_F(AgentGraph, CallsAPieceOfGraphAndHearsItsAnswer) {
  auto *tool = add<PhAgentToolNode>();
  tool->setName("echo");
  tool->setDescription("Says back what it is given");
  tool->setParameters({"word: what to say"});
  auto *result = add<PhAgentToolResultNode>();
  wire(agent, "agent", tool, "agent");
  wire(tool, "called", result, "return");
  wire(tool, "call", result, "call");
  wire(tool, "word", result, "result");

  provider->replies = {[](const PhAiRequest &) {
                         return callTool("echo",
                                         Json::object({{"word", "hello"}}));
                       },
                       [](const PhAiRequest &request) {
                         const auto *answer = lastToolResult(request);
                         return say(answer ? answer->content : "no answer");
                       }};
  startGraph();
  fire();
  ASSERT_TRUE(runUntil([&] { return pulses(agent, "done") == 1; }));
  EXPECT_TRUE(output(agent, "error").toString().empty())
      << output(agent, "error").toString();
  EXPECT_EQ(output(agent, "response").toString(), "\"hello\"");
  EXPECT_TRUE(offers(provider->asked().front(), "echo"));
}

namespace {
std::string systemText(const PhAiRequest &request) {
  for (const auto &m : request.messages)
    if (m.role == PhAiRole::System)
      return m.content;
  return {};
}
} // namespace

// Who it is comes first; how it is run follows, and asks for no report.
// Another program's tools, by MCP: the agent is offered what the asset and
// the node allow, and the call goes to the server.
TEST_F(AgentGraph, UsesTheToolsOfAnMcpServer) {
  PhMcpServer remote;
  remote.initialize();
  remote.catalog().add(
      {"add", "Adds a and b.", Json::object({{"type", "object"}}),
       [](const Json &args) {
         return Json::object(
             {{"sum", args["a"].asDouble() + args["b"].asDouble()}});
       }});
  remote.catalog().add({"multiply", "Multiplies a and b.",
                        Json::object({{"type", "object"}}),
                        [](const Json &) { return Json::object(); }});
  ASSERT_TRUE(remote.serveHttp(0));
  auto connection = std::make_shared<PhMcpConnectionResource>();
  connection->setName("calculator");
  connection->setTransport(PhMcpTransport::Http);
  connection->setUrl("http://127.0.0.1:" + std::to_string(remote.httpPort()) +
                     "/mcp");
  connection->setAllowedTools({"add", "multiply"});
  auto *tools = add<PhMcpToolsNode>();
  tools->setServer(PhRef<PhMcpConnectionResource>(connection));
  tools->setTools({"add"});
  wire(agent, "agent", tools, "agent");

  provider->replies = {[](const PhAiRequest &) {
                         return callTool("add",
                                         Json::object({{"a", 2}, {"b", 40}}));
                       },
                       [](const PhAiRequest &request) {
                         const auto *answer = lastToolResult(request);
                         return say(answer ? answer->content : "no answer");
                       }};
  agent->setToolAccess(PhAgentToolAccess::None);
  startGraph();
  fire();
  ASSERT_TRUE(runUntil(
      [&] { return pulses(agent, "done") + pulses(agent, "failed") == 1; }));
  EXPECT_TRUE(output(agent, "error").toString().empty())
      << output(agent, "error").toString();
  EXPECT_NE(output(agent, "response").toString().find("42"), std::string::npos)
      << output(agent, "response").toString();
  const auto first = provider->asked().front();
  EXPECT_TRUE(offers(first, "add"));
  EXPECT_FALSE(offers(first, "multiply")); // the node narrows it
  scene.stop();
  remote.stop();
}

// A conversation under a key goes on from run to run: what was said before
// is in the next run.
TEST_F(AgentGraph, RemembersTheConversationUnderItsKey) {
  auto *memory = add<PhConversationMemoryNode>();
  memory->setKey(
      "agent-test-" +
      std::to_string(
          std::chrono::steady_clock::now().time_since_epoch().count()));
  wire(memory, "conversation", agent, "conversation");
  provider->replies = {
      [](const PhAiRequest &) { return say("Hi, Mimi."); },
      [](const PhAiRequest &) { return say("You are Mimi."); }};
  startGraph();
  agent->findInput("prompt")->setValue(PhVariant(std::string("I am Mimi.")));
  fire();
  ASSERT_TRUE(runUntil([&] { return pulses(agent, "done") == 1; }));
  agent->findInput("prompt")->setValue(PhVariant(std::string("Who am I?")));
  fire();
  ASSERT_TRUE(runUntil([&] { return pulses(agent, "done") == 2; }));
  const std::string seen = lastUserText(provider->asked().back());
  EXPECT_NE(seen.find("User: I am Mimi."), std::string::npos) << seen;
  EXPECT_NE(seen.find("You: Hi, Mimi."), std::string::npos) << seen;
  EXPECT_NE(seen.find("Who am I?"), std::string::npos) << seen;
  memory->clear();
}

// A final answer of a shape: it is on `data`, and one out of shape is asked
// to be put right.
TEST_F(AgentGraph, AnAnswerOfTheSchemasShapeIsOnData) {
  agent->setSchema(R"({"type": "object", "properties": {"n": {"type":
      "integer"}}, "required": ["n"]})");
  provider->replies = {[](const PhAiRequest &) { return say("It is seven."); },
                       [](const PhAiRequest &) { return say(R"({"n": 7})"); }};
  startGraph();
  fire();
  ASSERT_TRUE(runUntil([&] { return pulses(agent, "done") == 1; }));
  const auto asked = provider->asked();
  ASSERT_EQ(asked.size(), 2u);
  EXPECT_NE(systemText(asked[0]).find("JSON Schema"), std::string::npos);
  EXPECT_EQ(Json::fromVariant(output(agent, "data"))["n"].asInt(), 7);
}

TEST_F(AgentGraph, ItIsWhoItsInstructionsSay) {
  provider->replies = {[](const PhAiRequest &) { return say("にゃ"); }};
  agent->setInstructions("あなたは猫のミミです。");
  startGraph();
  fire();
  ASSERT_TRUE(runUntil([&] { return pulses(agent, "done") == 1; }));
  const std::string system = systemText(provider->asked().front());
  EXPECT_EQ(system.rfind("あなたは猫のミミです。", 0), 0u) << system;
  EXPECT_EQ(system.find("summary"), std::string::npos) << system;
  EXPECT_NE(system.find("not change them"), std::string::npos); // ReadOnly
}

// Going on with a conversation, it is told when its setup changed -- or it
// keeps to what it said under the old one ("I may not edit").
TEST_F(AgentGraph, AChangedSetupIsToldInTheConversation) {
  provider->replies = {[](const PhAiRequest &) { return say("ok"); }};
  startGraph();
  fire();
  ASSERT_TRUE(runUntil([&] { return pulses(agent, "done") == 1; }));
  agent->setToolAccess(PhAgentToolAccess::Full);
  fire();
  ASSERT_TRUE(runUntil([&] { return pulses(agent, "done") == 2; }));
  const PhAiRequest second = provider->asked().back();
  EXPECT_NE(lastUserText(second).find("instructions changed"),
            std::string::npos);
  EXPECT_NE(systemText(second).find("You may change the scenes"),
            std::string::npos);
  EXPECT_NE(systemText(second).find("command_execute"), std::string::npos);
}

// On its own it is told the time, the words only when they are new, and --
// starting afresh each run -- what it said lately.
TEST_F(AgentGraph, AnIntervalIsToldTheTimeAndOnlyWhatIsNew) {
  int replies = 0;
  provider->replies = {[&](const PhAiRequest &) {
    return say("reply " + std::to_string(++replies));
  }};
  agent->setMode(PhAgentRunMode::Interval);
  agent->setInterval(0.1);
  startGraph();
  agent->findInput("prompt")->setValue(PhVariant(std::string("hello")));
  ASSERT_TRUE(runUntil([&] { return pulses(agent, "done") >= 2; }));
  const auto asked = provider->asked();
  const std::string first = lastUserText(asked[0]);
  const std::string second = lastUserText(asked[1]);
  EXPECT_NE(first.find("Now: "), std::string::npos) << first;
  EXPECT_NE(first.find("hello"), std::string::npos) << first;
  EXPECT_EQ(second.find("hello"), std::string::npos) << second;
  EXPECT_NE(second.find("No new message."), std::string::npos) << second;
  EXPECT_NE(second.find("since your last run"), std::string::npos) << second;
  EXPECT_NE(second.find("reply 1"), std::string::npos) << second;
}

// A message is said once, whatever starts the run: a timer's tick on the
// trigger is not the last words said again. Those that come while it is busy
// go together in the run after.
TEST_F(AgentGraph, EachMessageIsSentOnceAndNoneIsLostWhileBusy) {
  std::promise<void> release;
  std::shared_future<void> gate = release.get_future().share();
  std::atomic<int> calls = 0;
  provider->replies = {[&calls, gate](const PhAiRequest &) {
    if (++calls == 2)
      gate.wait();
    return say("ok");
  }};
  startGraph();
  auto *prompt = agent->findInput("prompt");
  prompt->setValue(PhVariant(std::string("確かに")));
  fire();
  ASSERT_TRUE(runUntil([&] { return pulses(agent, "done") == 1; }));

  fire(); // a tick, with nothing new said
  ASSERT_TRUE(runUntil([&] { return calls.load() == 2; }));
  prompt->setValue(PhVariant(std::string("何か")));
  for (int i = 0; i < 10; ++i)
    scene.graph().process();
  prompt->setValue(PhVariant(std::string("ギャグを")));
  fire();
  for (int i = 0; i < 10; ++i)
    scene.graph().process();
  release.set_value();
  ASSERT_TRUE(runUntil([&] { return pulses(agent, "done") == 3; }));

  const auto asked = provider->asked();
  ASSERT_EQ(asked.size(), 3u);
  const std::string tick = lastUserText(asked[1]);
  EXPECT_EQ(tick.find("確かに"), std::string::npos) << tick;
  EXPECT_NE(tick.find("No new message."), std::string::npos) << tick;
  const std::string after = lastUserText(asked[2]);
  EXPECT_NE(after.find("何か\nギャグを"), std::string::npos) << after;
}

TEST_F(AgentGraph, ReadOnlyAccessRefusesEdits) {
  const auto edit = [](const PhAiRequest &) {
    return callTool("mock_edit", Json::object());
  };
  const auto report = [](const PhAiRequest &request) {
    const auto *answer = lastToolResult(request);
    return say(answer ? answer->content : "");
  };
  provider->replies = {edit, report, edit, report}; // one pair per run
  agent->setToolAccess(PhAgentToolAccess::ReadOnly);
  startGraph();
  fire();
  ASSERT_TRUE(runUntil([&] { return pulses(agent, "done") == 1; }));
  EXPECT_EQ(edits, 0);
  EXPECT_NE(output(agent, "response").toString().find("rejected"),
            std::string::npos);

  agent->setToolAccess(PhAgentToolAccess::Full);
  fire();
  ASSERT_TRUE(runUntil([&] { return pulses(agent, "done") == 2; }));
  EXPECT_EQ(edits, 1);
}

// A loop runs by itself, and each run starts afresh rather than piling up a
// conversation that never ends.
TEST_F(AgentGraph, AnIntervalRunsByItselfFromWhatItSeesNow) {
  provider->replies = {[](const PhAiRequest &) { return say("tick"); }};
  agent->setMode(PhAgentRunMode::Interval);
  agent->setInterval(0.1);
  startGraph();
  ASSERT_TRUE(runUntil([&] { return pulses(agent, "done") >= 3; }));
  for (const auto &request : provider->asked())
    EXPECT_EQ(request.messages.size(), 2u); // system + this run's message
}

TEST_F(AgentGraph, OnChangeRunsWhenWhatItObservesChanges) {
  auto *distance = add<PhAgentObservationNode>();
  distance->setName("distance");
  wire(agent, "agent", distance, "agent");
  provider->replies = {[](const PhAiRequest &) { return say("seen"); }};
  agent->setMode(PhAgentRunMode::OnChange);
  agent->setInterval(0.1);
  distance->findInput("value")->setValue(PhVariant(1.0));
  startGraph();
  ASSERT_TRUE(runUntil([&] { return pulses(agent, "done") == 1; }));
  // Nothing changes: nothing runs.
  const auto quietUntil =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(300);
  while (std::chrono::steady_clock::now() < quietUntil)
    scene.graph().process();
  EXPECT_EQ(pulses(agent, "done"), 1);

  distance->findInput("value")->setValue(PhVariant(0.2));
  ASSERT_TRUE(runUntil([&] { return pulses(agent, "done") == 2; }));
  EXPECT_NE(lastUserText(provider->asked().back()).find("0.2"),
            std::string::npos);
}

// The safety side of a robot: a run that takes too long is stopped and fails,
// and with Reset what it drives goes back to rest.
TEST_F(AgentGraph, ATimedOutRunFailsAndPutsItsActionsBack) {
  auto *motor = add<PhAgentActionNode>();
  motor->setName("motor");
  motor->setDefaultValue("0");
  wire(agent, "agent", motor, "agent");
  provider->replies = {
      [](const PhAiRequest &) {
        return callTool("set_outputs", Json::object({{"motor", 1}}));
      },
      [](const PhAiRequest &) {
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
        return say("too late");
      }};
  agent->setTimeout(0.2);
  agent->setOnFailure(PhAgentFailureAction::Reset);
  startGraph();
  fire();
  ASSERT_TRUE(
      runUntil([&] { return output(motor, "value").toDouble() == 1.0; }));
  ASSERT_TRUE(runUntil([&] { return pulses(agent, "failed") == 1; }));
  EXPECT_EQ(output(agent, "error").toString(), "timed out after 0.2s");
  ASSERT_TRUE(
      runUntil([&] { return output(motor, "value").toDouble() == 0.0; }));
}

TEST_F(AgentGraph, AnActionWithHoldGoesBackWhenNotSetAgain) {
  auto *motor = add<PhAgentActionNode>();
  motor->setName("motor");
  motor->setHold(0.1);
  wire(agent, "agent", motor, "agent");
  provider->replies = {[](const PhAiRequest &) {
                         return callTool("set_outputs",
                                         Json::object({{"motor", 5}}));
                       },
                       [](const PhAiRequest &) { return say("set"); }};
  startGraph();
  fire();
  ASSERT_TRUE(runUntil([&] { return output(motor, "value").toDouble() == 5; }));
  ASSERT_TRUE(runUntil([&] { return output(motor, "value").toDouble() == 0; }));
}

TEST_F(AgentGraph, StopEndsARunAndSaysSo) {
  provider->replies = {[](const PhAiRequest &) {
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    return say("finished anyway");
  }};
  startGraph();
  fire();
  ASSERT_TRUE(runUntil([&] { return output(agent, "busy").toBool(); }));
  fire("stop");
  ASSERT_TRUE(runUntil([&] { return pulses(agent, "failed") == 1; }));
  EXPECT_EQ(output(agent, "error").toString(), "stopped");
}

TEST_F(AgentGraph, StopOnAWireEndsARunUnderWay) {
  auto *start = add<PulseNode>();
  auto *stop = add<PulseNode>();
  wire(start, "out", agent, "trigger");
  wire(stop, "out", agent, "stop");
  provider->replies = {[](const PhAiRequest &) {
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    return say("finished anyway");
  }};
  startGraph();
  start->due = true;
  ASSERT_TRUE(updateUntil([&] { return output(agent, "busy").toBool(); }));
  stop->due = true;
  ASSERT_TRUE(updateUntil([&] { return pulses(agent, "failed") == 1; }));
  EXPECT_EQ(output(agent, "error").toString(), "stopped");
}

TEST_F(AgentGraph, TriggerOnAWireWaitsForTheRunUnderWay) {
  auto *pulse = add<PulseNode>();
  wire(pulse, "out", agent, "trigger");
  provider->replies = {[](const PhAiRequest &) {
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    return say("finished");
  }};
  startGraph();
  pulse->due = true;
  ASSERT_TRUE(updateUntil([&] { return output(agent, "busy").toBool(); }));
  pulse->due = true;
  ASSERT_TRUE(updateUntil([&] { return pulses(agent, "done") == 2; }));
  EXPECT_EQ(pulses(agent, "failed"), 0);
  EXPECT_EQ(provider->asked().size(), 2u);
}

// The model node says how the model is asked; the agent knows none of it.
TEST_F(AgentGraph, ItThinksWithTheModelWiredIn) {
  provider->replies = {[](const PhAiRequest &) { return say("ok"); }};
  model->setModel("scripted-large");
  model->setTemperature(0.25f);
  model->setMaxTokens(512);
  EXPECT_NE(model->modelOptions().find("\nscripted-large"), std::string::npos);
  startGraph();
  fire();
  ASSERT_TRUE(runUntil([&] { return pulses(agent, "done") == 1; }));
  const PhAiRequest asked = provider->asked().front();
  EXPECT_EQ(asked.model, "scripted-large");
  EXPECT_FLOAT_EQ(asked.temperature, 0.25f);
  EXPECT_EQ(asked.maxTokens, 512);
}

// With no model wired it does not guess one: the run fails and says why.
TEST_F(AgentGraph, WithoutAModelItSaysSo) {
  for (auto *connection : scene.graph().connectionsForNode(agent))
    scene.graph().removeConnection(connection);
  startGraph();
  fire();
  ASSERT_TRUE(runUntil([&] { return pulses(agent, "failed") == 1; }));
  EXPECT_NE(output(agent, "error").toString().find("no model"),
            std::string::npos);
  EXPECT_TRUE(provider->asked().empty());
}

namespace {
// What a transcriber was handed.
struct Heard {
  std::vector<float> samples;
  int sampleRate = 0;
  std::string language;
};

class Listener {
public:
  std::mutex mutex;
  std::vector<Heard> heard;
};

// A transcriber node of the test's own: its one setting is a language. It
// hears "hello robot", or `says` in turn.
class TestTranscriberNode : public PhTranscriberNode {
public:
  std::shared_ptr<Listener> listener = std::make_shared<Listener>();
  std::string language;
  std::vector<std::string> says;

  std::shared_ptr<PhTranscriber> transcriber() const override {
    class Ears : public PhTranscriber {
    public:
      std::shared_ptr<Listener> listener;
      std::string language;
      std::vector<std::string> says;
      PhAiResponse transcribe(std::span<const float> samples,
                              int sampleRate) override {
        std::lock_guard lock(listener->mutex);
        listener->heard.push_back(
            {std::vector<float>(samples.begin(), samples.end()), sampleRate,
             language});
        if (says.empty())
          return say("hello robot");
        return say(says[(listener->heard.size() - 1) % says.size()]);
      }
    };
    auto made = std::make_shared<Ears>();
    made->listener = listener;
    made->language = language;
    made->says = says;
    return made;
  }
};

// 10 ms of a microphone: a voice (a 300 Hz tone) at `level`, or quiet.
class Voice {
public:
  std::shared_ptr<PhAudioBuffer> block(float level) {
    std::vector<float> samples(480);
    for (auto &s : samples)
      s = level * float(std::sin(2 * std::numbers::pi * 300 * _t++ / 48000.0));
    return std::make_shared<PhAudioBuffer>(std::move(samples), 1, 48000);
  }

private:
  size_t _t = 0;
};
} // namespace

// The Voice Activity node cuts the microphone's stream where speech starts
// and ends; Speech to Text hears each utterance once, whole.
TEST_F(AgentGraph, VoiceActivityCutsWhatSpeechToTextHears) {
  auto *detector = add<PhEnergyDetectorNode>();
  auto *vad = add<PhVoiceActivityNode>();
  wire(detector, "detector", vad, "detector");
  vad->setSilence(0.3);
  vad->setPreRoll(0.2);
  auto *transcriber = add<TestTranscriberNode>();
  transcriber->language = "ja";
  auto listener = transcriber->listener;
  auto *ears = add<PhSpeechToTextNode>();
  wire(transcriber, "transcriber", ears, "transcriber");
  wire(vad, "utterance", ears, "audio");
  startGraph();

  Voice voice;
  int64_t started = 0;
  bool spoke = false;
  auto feed = [&](float level, int blocks) {
    for (int i = 0; i < blocks; ++i) {
      vad->findInput("audio")->setValue(PhVariant(voice.block(level)));
      scene.graph().process();
      started = std::max(started, pulses(vad, "started"));
      spoke = spoke || output(vad, "speaking").toBool();
    }
  };
  feed(0.0f, 50); // quiet: nothing
  EXPECT_EQ(started, 0);
  feed(0.5f, 40); // 0.4 s of voice
  EXPECT_GT(started, 0);
  EXPECT_TRUE(spoke);
  feed(0.0f, 50); // 0.5 s of quiet ends it
  EXPECT_FALSE(output(vad, "speaking").toBool());
  ASSERT_TRUE(runUntil([&] { return pulses(ears, "heard") > 0; }));
  EXPECT_EQ(output(ears, "text").toString(), "hello robot");

  std::lock_guard lock(listener->mutex);
  ASSERT_EQ(listener->heard.size(), 1u);
  EXPECT_EQ(listener->heard[0].language, "ja");
  EXPECT_EQ(listener->heard[0].sampleRate, 48000);
  // The pre-roll, the voice and a short tail -- not the quiet that ended it.
  EXPECT_NEAR(listener->heard[0].samples.size() / 48000.0, 0.2 + 0.4 + 0.2,
              0.05);
}

// Push to talk: what is heard while `listen` is held is the utterance, quiet
// or not.
TEST_F(AgentGraph, VoiceActivityHoldsWhileListenIsTrue) {
  auto *vad = add<PhVoiceActivityNode>();
  vad->setMode(PhVoiceActivityMode::Hold);
  startGraph();
  Voice voice;
  auto feed = [&](bool listen, int blocks) {
    vad->findInput("listen")->setValue(PhVariant(listen));
    for (int i = 0; i < blocks; ++i) {
      vad->findInput("audio")->setValue(PhVariant(voice.block(0.01f)));
      scene.graph().process();
    }
  };
  feed(false, 5);
  EXPECT_FALSE(output(vad, "utterance").isValid());
  feed(true, 30);
  EXPECT_TRUE(output(vad, "speaking").toBool());
  feed(false, 1);
  auto utterance = output(vad, "utterance").getAs<PhAudioBuffer>();
  ASSERT_TRUE(utterance);
  EXPECT_EQ(utterance->frameCount(), 30 * 480);
  EXPECT_EQ(utterance->channels(), 1);
}

namespace {
// Sure, to 0.6, that everything it hears is speech.
class FairlySure : public PhVoiceDetector {
public:
  int sampleRate() const override { return 16000; }
  size_t frameSize() const override { return 320; }
  void process(const float *, size_t frames,
               std::vector<float> &probabilities) override {
    probabilities.insert(probabilities.end(), frames, 0.6f);
  }
  void reset() override {}
};

// A detector as a plugin's node gives one -- or, told it has no model, none,
// and why.
class TestDetectorNode : public PhVoiceDetectorNode {
public:
  bool missing = false;
  mutable int made = 0;

  void setMissing(bool value) {
    missing = value;
    detectorChanged();
  }

  std::unique_ptr<PhVoiceDetector>
  createDetector(std::string &error) const override {
    ++made;
    if (missing) {
      error = "no model for the test detector";
      return nullptr;
    }
    return std::make_unique<FairlySure>();
  }
};
} // namespace

// With no detector wired, Voice hears nothing rather than guessing with one,
// and says what to wire.
TEST_F(AgentGraph, VoiceActivityWithoutADetectorSaysSo) {
  auto *vad = add<PhVoiceActivityNode>();
  startGraph();
  Voice voice;
  for (int i = 0; i < 40; ++i) {
    vad->findInput("audio")->setValue(PhVariant(voice.block(0.5f)));
    scene.graph().process();
  }
  EXPECT_NE(output(vad, "error").toString().find("no detector"),
            std::string::npos);
  EXPECT_EQ(pulses(vad, "started"), 0);
  EXPECT_FALSE(output(vad, "speaking").toBool());
}

// The detector is made once, made again when what it is made of changes, and
// its threshold is the detector node's. One that cannot be made says why.
TEST_F(AgentGraph, VoiceActivityHearsThroughTheWiredDetector) {
  auto *detector = add<TestDetectorNode>();
  detector->setThreshold(0.7f);
  auto *vad = add<PhVoiceActivityNode>();
  wire(detector, "detector", vad, "detector");
  startGraph();
  Voice voice;
  auto feed = [&](int blocks) {
    for (int i = 0; i < blocks; ++i) {
      vad->findInput("audio")->setValue(PhVariant(voice.block(0.5f)));
      scene.graph().process();
    }
  };
  // Not sure enough for the node's threshold.
  feed(40);
  EXPECT_EQ(pulses(vad, "started"), 0);
  EXPECT_TRUE(output(vad, "error").toString().empty());
  detector->setThreshold(0.5f);
  feed(40);
  EXPECT_GT(pulses(vad, "started"), 0);
  EXPECT_EQ(detector->made, 1); // a threshold is no new detector

  detector->setMissing(true);
  feed(1);
  EXPECT_EQ(detector->made, 2);
  EXPECT_EQ(output(vad, "error").toString(), "no model for the test detector");
  EXPECT_FALSE(output(vad, "speaking").toBool());
}

// Wired straight to a microphone it would send 10 ms clicks; it says what is
// missing instead.
TEST_F(AgentGraph, SpeechToTextSaysAMicrophoneNeedsVoiceActivity) {
  auto *transcriber = add<TestTranscriberNode>();
  auto listener = transcriber->listener;
  auto *ears = add<PhSpeechToTextNode>();
  wire(transcriber, "transcriber", ears, "transcriber");
  startGraph();
  Voice voice;
  for (int i = 0; i < 20; ++i) {
    ears->findInput("audio")->setValue(PhVariant(voice.block(0.5f)));
    scene.graph().process();
  }
  EXPECT_NE(output(ears, "error").toString().find("Voice Activity"),
            std::string::npos);
  std::lock_guard lock(listener->mutex);
  EXPECT_TRUE(listener->heard.empty());
}

// A file arrives whole (the Audio Clip node puts the clip out at once): it is
// one recording, sent as it is, at its own rate and mixed to mono.
TEST_F(AgentGraph, SpeechToTextTakesAClipWhole) {
  auto *transcriber = add<TestTranscriberNode>();
  auto listener = transcriber->listener;
  auto *ears = add<PhSpeechToTextNode>();
  wire(transcriber, "transcriber", ears, "transcriber");
  startGraph();
  std::vector<float> stereo(2 * 22050, 0.25f); // 1 s at 22.05 kHz
  ears->findInput("audio")->setValue(
      PhVariant(std::make_shared<PhAudioBuffer>(std::move(stereo), 2, 22050)));
  ASSERT_TRUE(runUntil([&] { return pulses(ears, "heard") == 1; }));
  // The same clip again is not a new recording.
  for (int i = 0; i < 10; ++i)
    scene.graph().process();
  std::lock_guard lock(listener->mutex);
  ASSERT_EQ(listener->heard.size(), 1u);
  EXPECT_EQ(listener->heard[0].sampleRate, 22050);
  EXPECT_EQ(listener->heard[0].samples.size(), 22050u);
  EXPECT_FLOAT_EQ(listener->heard[0].samples[100], 0.25f);
}

// A wake word is found in either case, and taken off a line it begins.
TEST(PhWakeWord, IsFoundAndTakenOffTheLineItBegins) {
  EXPECT_FALSE(phFindWakeWord("立って", "ロボ").found);
  auto match = phFindWakeWord("ロボ、立って", "ロボ");
  EXPECT_TRUE(match.found);
  EXPECT_EQ(match.rest, "立って");
  match = phFindWakeWord("ねえ、ロボ。お座り", " ロボ , robo");
  EXPECT_TRUE(match.found);
  EXPECT_EQ(match.rest, "ねえ、ロボ。お座り"); // not at the start: kept whole
  match = phFindWakeWord("  Robo, sit!", "ロボ,robo");
  EXPECT_TRUE(match.found);
  EXPECT_EQ(match.rest, "sit!");
  match = phFindWakeWord("ロボ。", "ロボ");
  EXPECT_TRUE(match.found);
  EXPECT_EQ(match.rest, "");
  EXPECT_FALSE(phFindWakeWord("ロボ", " , ").found); // no words
}

// With wake words, a line is heard when it holds one, when it began within
// awakeFor of the last line heard, or while `awake` is true; anything else is
// overheard.
TEST_F(AgentGraph, SpeechToTextHearsOnlyWhatIsForItWithWakeWords) {
  auto *transcriber = add<TestTranscriberNode>();
  transcriber->says = {"今日は暑いね", "ロボ、立って", "お座り",
                       "お座り",       "Robo",         "伏せて",
                       "伏せて",       "ロボ、立って", "立って"};
  auto *ears = add<PhSpeechToTextNode>();
  ears->setWakeWords("ロボ, robo");
  ears->setAwakeFor(0.3);
  wire(transcriber, "transcriber", ears, "transcriber");
  startGraph();
  int64_t heard = 0, ignored = 0, woke = 0;
  auto line = [&](double seconds = 0.25) {
    std::vector<float> clip(static_cast<size_t>(seconds * 22050), 0.25f);
    ears->findInput("audio")->setValue(
        PhVariant(std::make_shared<PhAudioBuffer>(std::move(clip), 1, 22050)));
    EXPECT_TRUE(runUntil([&] {
      return pulses(ears, "heard") + pulses(ears, "ignored") +
                 pulses(ears, "woke") >
             heard + ignored + woke;
    }));
    for (int i = 0; i < 3; ++i) // a line with a wake word fires two
      scene.graph().process();
    const bool wasHeard = pulses(ears, "heard") > heard;
    heard = pulses(ears, "heard");
    ignored = pulses(ears, "ignored");
    woke = pulses(ears, "woke");
    return wasHeard;
  };
  const auto pause = [] {
    std::this_thread::sleep_for(std::chrono::milliseconds(700));
  };

  EXPECT_FALSE(line()); // someone else's
  EXPECT_EQ(output(ears, "overheard").toString(), "今日は暑いね");
  EXPECT_TRUE(line()); // its name
  EXPECT_EQ(output(ears, "text").toString(), "立って");
  EXPECT_EQ(woke, 1);
  EXPECT_TRUE(line()); // the conversation goes on
  EXPECT_EQ(output(ears, "text").toString(), "お座り");
  pause();
  EXPECT_FALSE(line()); // and ends
  EXPECT_FALSE(line()); // the name alone: woken, nothing heard
  EXPECT_EQ(woke, 2);
  EXPECT_TRUE(line()); // listening now
  EXPECT_EQ(output(ears, "text").toString(), "伏せて");
  pause();
  ears->findInput("awake")->setValue(PhVariant(true)); // push to talk
  scene.graph().process();
  ears->findInput("awake")->setValue(PhVariant(false));
  EXPECT_TRUE(line());
  // Begun within the window, though it arrives after it closed (a long line,
  // or a slow transcription): heard.
  pause();
  EXPECT_TRUE(line()); // its name
  std::this_thread::sleep_for(std::chrono::milliseconds(400));
  EXPECT_TRUE(line(1.0)); // began 0.6 s before it arrived
  EXPECT_EQ(ignored, 2);
}

// With no transcriber wired in, a recording fails and says why.
TEST_F(AgentGraph, SpeechToTextWithoutATranscriberSaysSo) {
  auto *ears = add<PhSpeechToTextNode>();
  startGraph();
  std::vector<float> clip(22050, 0.25f);
  ears->findInput("audio")->setValue(
      PhVariant(std::make_shared<PhAudioBuffer>(std::move(clip), 1, 22050)));
  ASSERT_TRUE(runUntil([&] { return pulses(ears, "failed") == 1; }));
  EXPECT_NE(output(ears, "error").toString().find("no transcriber"),
            std::string::npos);
}

// A camera on an Observation: the picture goes along as a picture, at the size
// the Observation asks for, and the message says what it was.
TEST_F(AgentGraph, ACameraIsShownAsAPictureAtTheSizeAsked) {
  auto *camera = add<PhAgentObservationNode>();
  camera->setName("camera");
  camera->setMaxImageSize(640);
  wire(agent, "agent", camera, "agent");
  camera->findInput("value")->setValue(frame(1920, 1080));
  provider->replies = {[](const PhAiRequest &) { return say("seen"); }};
  startGraph();
  fire();
  ASSERT_TRUE(runUntil([&] { return pulses(agent, "done") == 1; }));
  EXPECT_TRUE(output(agent, "error").toString().empty())
      << output(agent, "error").toString();

  const auto request = provider->asked().front();
  ASSERT_EQ(picturesIn(request), 1u) << lastUserText(request);
  const PhAiImage &picture = request.messages.back().images.front();
  EXPECT_EQ(picture.mimeType, "image/jpeg");
  EXPECT_EQ(sentSize(picture), std::make_pair(640, 360));
  const std::string seen = lastUserText(request);
  EXPECT_NE(seen.find("camera: the attached picture camera.jpg (640x360, "
                      "scaled from 1920x1080)"),
            std::string::npos)
      << seen;
}

// OnRequest: the run's message only names the picture; the agent looks when
// it wants to, at just the ones it names.
TEST_F(AgentGraph, APictureOnRequestIsSeenOnlyWhenAskedFor) {
  auto *front = add<PhAgentObservationNode>();
  front->setName("front");
  front->setShown(PhAgentObservationShown::OnRequest);
  auto *back = add<PhAgentObservationNode>();
  back->setName("back");
  back->setShown(PhAgentObservationShown::OnRequest);
  wire(agent, "agent", front, "agent");
  wire(agent, "agent", back, "agent");
  front->findInput("value")->setValue(frame(320, 240));
  back->findInput("value")->setValue(frame(320, 240));
  provider->replies = {[](const PhAiRequest &) {
                         return callTool(
                             "read_observations",
                             Json::object({{"names", Json::array({"front"})}}));
                       },
                       [](const PhAiRequest &) { return say("looked"); }};
  agent->setToolAccess(PhAgentToolAccess::None);
  startGraph();
  fire();
  ASSERT_TRUE(runUntil([&] { return pulses(agent, "done") == 1; }));

  const auto asked = provider->asked();
  ASSERT_EQ(asked.size(), 2u);
  EXPECT_EQ(picturesIn(asked[0]), 0u);
  EXPECT_NE(lastUserText(asked[0]).find("front: a picture (320x240), not "
                                        "attached"),
            std::string::npos)
      << lastUserText(asked[0]);
  const PhAiMessage *result = lastToolResult(asked[1]);
  ASSERT_NE(result, nullptr);
  EXPECT_EQ(result->images.size(), 1u) << result->content;
  EXPECT_NE(result->content.find("\"front\""), std::string::npos);
  EXPECT_EQ(result->content.find("\"back\""), std::string::npos);
}

// A model that does not see is not quietly shown nothing.
TEST_F(AgentGraph, AModelThatCannotSeeFailsWhenShownAPicture) {
  provider->vision = false;
  auto *camera = add<PhAgentObservationNode>();
  camera->setName("camera");
  wire(agent, "agent", camera, "agent");
  camera->findInput("value")->setValue(frame(64, 64));
  provider->replies = {[](const PhAiRequest &) { return say("blind"); }};
  startGraph();
  fire();
  ASSERT_TRUE(runUntil([&] { return pulses(agent, "failed") == 1; }));
  EXPECT_NE(output(agent, "error").toString().find("does not see images"),
            std::string::npos);
  EXPECT_TRUE(provider->asked().empty());
}

// A conversation that goes on keeps only the latest pictures: every run would
// otherwise send every frame it was ever shown.
TEST_F(AgentGraph, AConversationKeepsOnlyTheLatestPictures) {
  auto *camera = add<PhAgentObservationNode>();
  camera->setName("camera");
  wire(agent, "agent", camera, "agent");
  agent->setKeptImages(2);
  provider->replies = {[](const PhAiRequest &) { return say("seen"); }};
  startGraph();
  for (int run = 1; run <= 4; ++run) {
    camera->findInput("value")->setValue(frame(32 + run, 32));
    fire();
    ASSERT_TRUE(runUntil([&] { return pulses(agent, "done") == run; }));
  }
  const auto last = provider->asked().back();
  EXPECT_EQ(picturesIn(last), 2u);
  // The run before the last two says it was shown a picture no longer kept.
  size_t notes = 0;
  for (const auto &message : last.messages)
    if (message.content.find("earlier picture no longer kept") !=
        std::string::npos)
      ++notes;
  EXPECT_EQ(notes, 2u);
  EXPECT_EQ(last.messages.back().images.size(), 1u); // what it sees now
}

// A camera changes every frame; with wakesAgent off it does not run an
// OnChange agent, the sensor next to it does.
TEST_F(AgentGraph, ACameraThatDoesNotWakeLeavesOnChangeToTheSensors) {
  auto *camera = add<PhAgentObservationNode>();
  camera->setName("camera");
  camera->setWakesAgent(false);
  auto *distance = add<PhAgentObservationNode>();
  distance->setName("distance");
  wire(agent, "agent", camera, "agent");
  wire(agent, "agent", distance, "agent");
  provider->replies = {[](const PhAiRequest &) { return say("seen"); }};
  agent->setMode(PhAgentRunMode::OnChange);
  agent->setInterval(0.1);
  distance->findInput("value")->setValue(PhVariant(1.0));
  camera->findInput("value")->setValue(frame(16, 16));
  startGraph();
  ASSERT_TRUE(runUntil([&] { return pulses(agent, "done") == 1; }));

  // New frames keep coming: nothing runs.
  const auto quietUntil =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(400);
  while (std::chrono::steady_clock::now() < quietUntil) {
    camera->findInput("value")->setValue(frame(16, 16));
    scene.graph().process();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  EXPECT_EQ(pulses(agent, "done"), 1);

  distance->findInput("value")->setValue(PhVariant(0.2));
  ASSERT_TRUE(runUntil([&] { return pulses(agent, "done") == 2; }));
}

// A value that has not changed for a while says so: a camera that froze, a
// sensor that stopped reporting.
TEST_F(AgentGraph, AValueThatStoppedChangingSaysForHowLong) {
  auto *distance = add<PhAgentObservationNode>();
  distance->setName("distance");
  wire(agent, "agent", distance, "agent");
  distance->findInput("value")->setValue(PhVariant(1.5));
  provider->replies = {[](const PhAiRequest &) { return say("seen"); }};
  startGraph();
  const auto until =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(2600);
  while (std::chrono::steady_clock::now() < until) {
    scene.graph().process();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  fire();
  ASSERT_TRUE(runUntil([&] { return pulses(agent, "done") == 1; }));
  const std::string seen = lastUserText(provider->asked().front());
  EXPECT_NE(seen.find("distance: 1.5 (unchanged for "), std::string::npos)
      << seen;
}
