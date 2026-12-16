#include <PhEngine.hpp>
#include <ai/PhAiServer.hpp>
#include <ai/PhMcpServer.hpp>
#include <ai/PhToolCatalog.hpp>
#include <reflection/PhVariant.hpp>
#include <resource/ai/PhMcpConnectionResource.hpp>
#include <scene/graph/PhGraphPort.hpp>
#include <scene/graph/PhGraphScene.hpp>
#include <scene/graph/nodes/ai/PhAgentNode.hpp>
#include <scene/graph/nodes/ai/PhLlmNode.hpp>
#include <scene/graph/nodes/ai/PhMcpToolsNode.hpp>
#include <scene/graph/nodes/flow/PhIfNode.hpp>
#include <scene/graph/nodes/text/PhJsonGetNode.hpp>
#include <serialization/PhArchive.hpp>
#include "PhOllamaModelNodes.hpp"
#include "PhOllamaProvider.hpp"
#include "PhTestProviders.hpp"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <thread>
#include <utility>

#include <gtest/gtest.h>

// Against a running Ollama: the model is named in PH_OLLAMA_MODEL (as
// qwen3:1.7b), and the test is skipped without it.
namespace {

const char *kAsk = "次の問い合わせを分類してください。category は incident か "
                   "question。urgent は至急の対応が要るなら true。summary "
                   "は日本語で短く。\n\n問い合わせ: {{text}}";
const char *kTriage = R"({"type": "object", "properties": {
  "category": {"type": "string", "enum": ["incident", "question"]},
  "urgent": {"type": "boolean"}, "summary": {"type": "string"}},
  "required": ["category", "urgent", "summary"],
  "additionalProperties": false})";

std::string ollamaModel() {
  const char *model = std::getenv("PH_OLLAMA_MODEL");
  return model ? model : "";
}

struct OllamaGraph : ::testing::Test {
  PhTestProviders providers;
  PhGraphScene scene;

  void SetUp() override {
    if (ollamaModel().empty())
      GTEST_SKIP() << "set PH_OLLAMA_MODEL to run against Ollama";
    auto &engine = PhEngine::getInstance();
    if (!engine.findSubsystem<PhAiServer>())
      engine.registerSubsystem(std::make_unique<PhAiServer>());
    // An agent's tool loop runs on the engine's catalog, as in the app.
    if (!engine.findSubsystem<PhMcpServer>()) {
      engine.registerSubsystem(std::make_unique<PhMcpServer>());
      engine.getSubsystem<PhMcpServer>().initialize();
    }
    providers.add(std::make_shared<PhOllamaProvider>());
  }
  void TearDown() override { scene.stop(); }

  template <typename T> T *add() {
    auto node = std::make_shared<T>();
    T *raw = node.get();
    scene.addNode(std::move(node));
    return raw;
  }
  void wire(PhGraphNode *from, const std::string &out, PhGraphNode *to,
            const std::string &in) {
    ASSERT_TRUE(scene.connectByPortNames(from, out, to, in))
        << out << " -> " << in;
  }
  bool runUntil(const std::function<bool()> &done, int seconds = 120) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    while (std::chrono::steady_clock::now() < deadline) {
      scene.update(0.016); // as a running scene steps
      if (done())
        return true;
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return false;
  }
};

// Pulses from inside a step when told to, as a trigger does.
class Start : public PhGraphNode {
public:
  bool due = false;
  Start() { addExecOutput("out"); }
  void process() override {
    if (std::exchange(due, false))
      trigger("out");
  }
};

// Counts the pulses that reach it.
class Counter : public PhGraphNode {
public:
  int count = 0;
  Counter() {
    setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
    addExecInput("in");
  }
  void process() override { ++count; }
};

} // namespace

// The triage of the flow references: a message sorted into a shape, a branch
// on it. Prints what it decided and how long it took, to set beside n8n's and
// Dify's.
TEST_F(OllamaGraph, SortsAMessageIntoTheTriageShapeAndBranchesOnIt) {
  auto *model = add<PhOllamaModelNode>();
  model->setModel(ollamaModel());
  auto *llm = add<PhLlmNode>();
  llm->setPrompt(kAsk);
  llm->setSchema(kTriage);
  auto *urgent = add<PhJsonGetNode>();
  urgent->setPath("urgent");
  auto *branch = add<PhIfNode>();
  wire(model, "model", llm, "model");
  wire(llm, "data", urgent, "json");
  wire(urgent, "value", branch, "condition");
  wire(llm, "done", branch, "in");
  auto *start = add<Start>();
  wire(start, "out", llm, "trigger");
  auto *page = add<Counter>();
  auto *queue = add<Counter>();
  auto *failed = add<Counter>();
  wire(branch, "true", page, "in");
  wire(branch, "false", queue, "in");
  wire(llm, "failed", failed, "in");
  scene.start();

  struct Case {
    const char *text;
    const char *category;
    bool urgent;
  };
  for (const Case &c :
       {Case{"サーバーが落ちて誰もログインできません。至急対応してください。",
             "incident", true},
        Case{"来月の営業時間を教えてください。", "question", false}}) {
    llm->findInput("text")->setValue(PhVariant(std::string(c.text)));
    const int pages = page->count, queues = queue->count;
    const auto started = std::chrono::steady_clock::now();
    start->due = true;
    ASSERT_TRUE(runUntil([&] {
      return failed->count > 0 || page->count + queue->count > pages + queues;
    }));
    const double seconds = std::chrono::duration<double>(
                               std::chrono::steady_clock::now() - started)
                               .count();
    ASSERT_EQ(failed->count, 0) << llm->findOutput("error")->value().toString();
    const PhArchive shape =
        PhArchive::fromVariant(llm->findOutput("data")->value());
    const bool paged = page->count > pages;
    std::cout << "phantom " << seconds << " s " << shape.toJson() << " route "
              << (paged ? "page" : "queue") << std::endl;
    EXPECT_EQ(shape["category"].asString(), c.category);
    EXPECT_EQ(paged, c.urgent);
    EXPECT_FALSE(shape["summary"].asString().empty());
  }
}

// An agent on the same model with another program's tool, by MCP: it calls
// it and answers from what it said.
TEST_F(OllamaGraph, AnAgentUsesAToolOfAnMcpServer) {
  std::atomic<int> calls = 0;
  PhMcpServer remote;
  remote.initialize();
  remote.catalog().add(
      {"stock_count", "How many of an item are in the warehouse.",
       PhArchive::fromJson(R"({"type": "object", "properties": {"item":
           {"type": "string", "description": "The item's name"}},
           "required": ["item"]})"),
       [&](const PhArchive &args) {
         ++calls;
         return PhArchive::object(
             {{"item", args["item"].asString()}, {"count", 37}});
       }});
  ASSERT_TRUE(remote.serveHttp(0));
  auto connection = std::make_shared<PhMcpConnectionResource>();
  connection->setName("warehouse");
  connection->setTransport(PhMcpTransport::Http);
  connection->setUrl("http://127.0.0.1:" + std::to_string(remote.httpPort()) +
                     "/mcp");
  connection->setAllowedTools({"stock_count"});

  auto *model = add<PhOllamaModelNode>();
  model->setModel(ollamaModel());
  auto *agent = add<PhAgentNode>();
  agent->setToolAccess(PhAgentToolAccess::None);
  agent->setSchema(R"({"type": "object", "properties": {"count":
      {"type": "integer"}}, "required": ["count"]})");
  auto *tools = add<PhMcpToolsNode>();
  tools->setServer(PhRef<PhMcpConnectionResource>(connection));
  auto *start = add<Start>();
  auto *done = add<Counter>();
  auto *failed = add<Counter>();
  wire(model, "model", agent, "model");
  wire(agent, "agent", tools, "agent");
  wire(start, "out", agent, "trigger");
  wire(agent, "done", done, "in");
  wire(agent, "failed", failed, "in");
  scene.start();
  agent->findInput("prompt")->setValue(
      PhVariant(std::string("How many red chairs are in the warehouse?")));
  const auto started = std::chrono::steady_clock::now();
  start->due = true;
  ASSERT_TRUE(runUntil([&] { return done->count + failed->count > 0; }));
  const double seconds =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - started)
          .count();
  ASSERT_EQ(failed->count, 0) << agent->findOutput("error")->value().toString();
  const PhArchive answer =
      PhArchive::fromVariant(agent->findOutput("data")->value());
  std::cout << "phantom agent " << seconds << " s, " << calls.load()
            << " call(s): " << answer.toJson() << std::endl;
  EXPECT_GE(calls.load(), 1);
  EXPECT_EQ(answer["count"].asInt(), 37);
  scene.stop();
  remote.stop();
}
