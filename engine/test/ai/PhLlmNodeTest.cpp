#include "scene/graph/nodes/ai/PhLlmNode.hpp"

#include "ai/PhAiProvider.hpp"
#include "ai/PhAiTypes.hpp"
#include "reflection/PhVariant.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "scene/graph/nodes/ai/PhChatModelNode.hpp"

#include <memory>
#include <string>
#include <thread>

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
    scene.addNode(made);
    if (!withModel)
      return;
    auto model = std::make_shared<MockModelNode>();
    scene.addNode(model);
    scene.connectByPortNames(model.get(), "model", node, "model");
  }
};

// Drive the async node until it publishes an output (or give up).
std::string driveUntilResponse(PhLlmNode &node) {
  for (int i = 0; i < 200000; ++i) {
    node.process();
    const std::string out = node.getOutputs()[0]->value().toString();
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
    ASSERT_GT(node.getOutputs().size(), 2u);
    EXPECT_TRUE(node.getOutputs()[2]->isExec());
    EXPECT_EQ(node.getOutputs()[2]->value().toInteger(), 1);
    ASSERT_GT(node.getOutputs().size(), 3u);
    EXPECT_TRUE(node.getOutputs()[3]->isExec());
    EXPECT_FALSE(node.getOutputs()[3]->value().isValid());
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
      error = node.getOutputs()[1]->value().toString();
      std::this_thread::yield();
    }
    EXPECT_NE(error.find("no model"), std::string::npos) << error;
    ASSERT_GT(node.getOutputs().size(), 2u);
    EXPECT_TRUE(node.getOutputs()[2]->isExec());
    EXPECT_EQ(node.getOutputs()[2]->value().toInteger(), 1);
    ASSERT_GT(node.getOutputs().size(), 3u);
    EXPECT_TRUE(node.getOutputs()[3]->isExec());
    EXPECT_EQ(node.getOutputs()[3]->value().toInteger(), 1);
  }
}
