#include "graph/nodes/ai/PhLlmNode.hpp"

#include "ai/PhAiProvider.hpp"
#include "ai/PhAiTypes.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhGraphValue.hpp"
#include "graph/nodes/ai/PhChatModelNode.hpp"
#include "graph/nodes/ai/PhConversationMemoryNode.hpp"
#include "reflection/PhVariant.hpp"
#include "scene/graph/PhGraphScene.hpp"

#include <chrono>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

// A provider that echoes the last user message; no network involved.
class MockProvider : public PhAiProvider {
public:
  std::string name() const override { return "mock"; }
  PhAiResponse complete(const PhAiRequest &request) override {
    std::string prompt;
    for (const auto &m : request.messages)
      if (m.role == PhAiRole::User)
        prompt = m.content;
    PhAiResponse r;
    r.ok = true;
    r.message.role = PhAiRole::Assistant;
    r.message.content = "echo:" + prompt;
    return r;
  }
};

// The mock's model, as a plugin's model node gives it.
class MockModelNode : public PhChatModelNode {
public:
  std::shared_ptr<PhChatModel> chatModel(std::string &) const override {
    return phChatModel(std::make_shared<MockProvider>(), {});
  }
};

// An LLM node in a graph, with a model wired into its `model` (or not).
struct Wired {
  PhGraphScene scene;
  PhLlmNode *node = nullptr;

  explicit Wired(bool withModel = true) {
    auto made = std::make_shared<PhLlmNode>();
    node = made.get();
    scene.graph().addNode(made);
    if (!withModel)
      return;
    auto model = std::make_shared<MockModelNode>();
    scene.graph().addNode(model);
    scene.graph().connectByPortNames(model.get(), "model", node, "model");
  }
};

// Drive the async node until it publishes an output (or give up).
std::string driveUntilResponse(PhLlmNode &node) {
  for (int i = 0; i < 200000; ++i) {
    node.process();
    const std::string out = node.findOutput("response")->value().toString();
    if (!out.empty())
      return out;
    std::this_thread::yield();
  }
  return {};
}

} // namespace

TEST(PhLlmNode, CompletesWithTheWiredModel) {
  {
    Wired graph;
    PhLlmNode &node = *graph.node;
    EXPECT_EQ(node.executionPolicy(), PhGraphExecutionPolicy::OnExecute);
    ASSERT_GT(node.getInputs().size(), 2u);
    EXPECT_TRUE(node.getInputs()[0]->isExec());
    EXPECT_TRUE(node.getInputs()[1]->isData());
    EXPECT_TRUE(node.getInputs()[2]->isData());
    node.getInputs()[1]->setValue(PhVariant(std::string("hello")));
    node.getInputs()[0]->setValue(PhVariant(std::string("go")));

    EXPECT_EQ(driveUntilResponse(node), "echo:hello");
    EXPECT_EQ(node.findOutput("done")->value().toInteger(), 1);
    EXPECT_FALSE(node.findOutput("failed")->value().isValid());
  }
}

TEST(PhLlmNode, ReportsErrorWithoutAModel) {
  {
    Wired graph(false);
    PhLlmNode &node = *graph.node;
    node.getInputs()[1]->setValue(PhVariant(std::string("hi")));
    node.getInputs()[0]->setValue(PhVariant(std::string("go")));

    std::string error;
    for (int i = 0; i < 200000 && error.empty(); ++i) {
      node.process();
      error = node.findOutput("error")->value().toString();
      std::this_thread::yield();
    }
    EXPECT_NE(error.find("no model"), std::string::npos) << error;
    EXPECT_EQ(node.findOutput("done")->value().toInteger(), 0);
    EXPECT_EQ(node.findOutput("failed")->value().toInteger(), 1);
  }
}

namespace {

// Answers from a script, one reply a request, and keeps what it was asked.
struct Script {
  std::mutex mutex;
  std::vector<std::string> replies;
  std::vector<PhAiRequest> asked;
  bool holdsSchema = false;
};

class ScriptedProvider : public PhAiProvider {
public:
  explicit ScriptedProvider(std::shared_ptr<Script> script)
      : _script(std::move(script)) {}
  std::string name() const override { return "scripted"; }
  bool supportsSchema() const override { return _script->holdsSchema; }
  PhAiResponse complete(const PhAiRequest &request) override {
    std::lock_guard lock(_script->mutex);
    _script->asked.push_back(request);
    PhAiResponse r;
    r.ok = true;
    r.message.role = PhAiRole::Assistant;
    const size_t at = _script->asked.size() - 1;
    r.message.content = at < _script->replies.size() ? _script->replies[at]
                                                     : _script->replies.back();
    return r;
  }

private:
  std::shared_ptr<Script> _script;
};

class ScriptedModelNode : public PhChatModelNode {
public:
  std::shared_ptr<Script> script = std::make_shared<Script>();
  std::shared_ptr<PhChatModel> chatModel(std::string &) const override {
    return phChatModel(std::make_shared<ScriptedProvider>(script), {});
  }
};

struct Scripted {
  PhGraphScene scene;
  PhLlmNode *node = nullptr;
  ScriptedModelNode *model = nullptr;

  explicit Scripted(std::vector<std::string> replies) {
    auto made = std::make_shared<PhLlmNode>();
    node = made.get();
    scene.graph().addNode(made);
    auto wired = std::make_shared<ScriptedModelNode>();
    model = wired.get();
    model->script->replies = std::move(replies);
    scene.graph().addNode(wired);
    scene.graph().connectByPortNames(model, "model", node, "model");
  }

  // Asks `prompt` and waits for done or failed.
  void ask(const std::string &prompt) {
    const int64_t before = node->findOutput("done")->value().toInteger() +
                           node->findOutput("failed")->value().toInteger();
    node->findInput("prompt")->setValue(PhVariant(prompt));
    node->findInput("trigger")->setValue(PhVariant(prompt + "!"));
    for (int i = 0; i < 2000000; ++i) {
      node->process();
      if (node->findOutput("done")->value().toInteger() +
              node->findOutput("failed")->value().toInteger() >
          before)
        return;
      std::this_thread::yield();
    }
    FAIL() << "no answer to " << prompt;
  }
};

const char *kTriage =
    R"({"type": "object", "properties": {"category": {"type": "string",
        "enum": ["incident", "question"]}, "urgent": {"type": "boolean"}},
        "required": ["category", "urgent"]})";

} // namespace

TEST(PhLlmNode, AReplyOfTheSchemasShapeIsOnData) {
  Scripted graph({"Sure! ```json\n{\"category\": \"incident\", \"urgent\": "
                  "true}\n```"});
  graph.node->setSchema(kTriage);
  graph.ask("The server is down.");
  const PhVariant data = graph.node->findOutput("data")->value();
  EXPECT_EQ(phValueText(*phValueAt(data, "category")), "incident");
  EXPECT_EQ(phValueText(*phValueAt(data, "urgent")), "true");
  EXPECT_EQ(graph.node->findOutput("done")->value().toInteger(), 1);
  // A model that does not hold a schema is told it.
  ASSERT_EQ(graph.model->script->asked.size(), 1u);
  const PhAiRequest &asked = graph.model->script->asked[0];
  EXPECT_TRUE(asked.schema.isNull());
  ASSERT_EQ(asked.messages.front().role, PhAiRole::System);
  EXPECT_NE(asked.messages.front().content.find("JSON Schema"),
            std::string::npos);
}

TEST(PhLlmNode, AModelThatHoldsTheSchemaIsGivenIt) {
  Scripted graph({R"({"category": "question", "urgent": false})"});
  graph.model->script->holdsSchema = true;
  graph.node->setSchema(kTriage);
  graph.ask("When do you open?");
  const PhAiRequest &asked = graph.model->script->asked.at(0);
  EXPECT_EQ(asked.schema["required"][0].asString(), "category");
  EXPECT_EQ(asked.messages.size(), 1u); // nothing added to what it is told
  EXPECT_EQ(phValueText(*phValueAt(graph.node->findOutput("data")->value(),
                                   "category")),
            "question");
}

TEST(PhLlmNode, AReplyOutOfShapeIsAskedAgainWithWhatIsWrong) {
  Scripted graph({R"({"category": "outage", "urgent": true})",
                  R"({"category": "incident", "urgent": true})"});
  graph.node->setSchema(kTriage);
  graph.ask("The server is down.");
  ASSERT_EQ(graph.model->script->asked.size(), 2u);
  const auto &again = graph.model->script->asked[1].messages;
  EXPECT_EQ(again[again.size() - 2].role, PhAiRole::Assistant);
  EXPECT_NE(again.back().content.find("category: should be one of"),
            std::string::npos)
      << again.back().content;
  EXPECT_EQ(phValueText(*phValueAt(graph.node->findOutput("data")->value(),
                                   "category")),
            "incident");
}

TEST(PhLlmNode, AReplyThatNeverFitsFails) {
  Scripted graph({"I cannot say."});
  graph.node->setSchema(kTriage);
  graph.ask("The server is down.");
  EXPECT_EQ(graph.model->script->asked.size(), 3u); // asked again twice
  EXPECT_EQ(graph.node->findOutput("failed")->value().toInteger(), 1);
  EXPECT_NE(
      graph.node->findOutput("error")->value().toString().find("not JSON"),
      std::string::npos);
}

TEST(PhLlmNode, ASchemaThatIsNotJsonSaysSoAndFails) {
  Scripted graph({"{}"});
  graph.node->setSchema("{type: object");
  EXPECT_EQ(graph.node->status().severity, PhSeverity::Error);
  graph.ask("hi");
  EXPECT_TRUE(graph.model->script->asked.empty());
  EXPECT_NE(
      graph.node->findOutput("error")->value().toString().find("not JSON"),
      std::string::npos);
}

TEST(PhLlmNode, AConversationGoesOnUnderItsKey) {
  Scripted graph({"Hello, Ann.", "You are Ann.", "Hello, Bo."});
  auto memory = std::make_shared<PhConversationMemoryNode>();
  graph.scene.graph().addNode(memory);
  graph.scene.graph().connectByPortNames(memory.get(), "conversation",
                                         graph.node, "conversation");
  const std::string key =
      "llm-test-" +
      std::to_string(
          std::chrono::steady_clock::now().time_since_epoch().count());
  memory->setKey(key + "-{{user}}");
  ASSERT_NE(memory->findInput("user"), nullptr);

  memory->findInput("user")->setValue(PhVariant(std::string("ann")));
  graph.ask("I am Ann.");
  graph.ask("Who am I?");
  memory->findInput("user")->setValue(PhVariant(std::string("bo")));
  graph.ask("I am Bo.");

  const auto &asked = graph.model->script->asked;
  ASSERT_EQ(asked.size(), 3u);
  EXPECT_EQ(asked[0].messages.size(), 1u);
  // Ann's second question comes after her first and its reply.
  ASSERT_EQ(asked[1].messages.size(), 3u);
  EXPECT_EQ(asked[1].messages[0].content, "I am Ann.");
  EXPECT_EQ(asked[1].messages[1].content, "Hello, Ann.");
  // Bo's is a conversation of its own.
  EXPECT_EQ(asked[2].messages.size(), 1u);
  EXPECT_EQ(phMemoryConversations()->load(key + "-ann", 10).size(), 4u);
  memory->setKey(key + "-ann");
  memory->clear();
  EXPECT_TRUE(phMemoryConversations()->load(key + "-ann", 10).empty());
}
