#include "PhLlmNode.hpp"
#include "PhAiProvider.hpp"
#include "PhAiServer.hpp"
#include "PhAiTypes.hpp"
#include "PhEngine.hpp"
#include "PhGraphPort.hpp"
#include "PhVariant.hpp"
#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <thread>

namespace {

// A provider that echoes the last user message; no network involved.
class MockProvider : public PhAiProvider {
public:
  std::string name() const override { return "mock"; }
  Kind kind() const override { return Kind::Api; }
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

PhAiServer *ensureAiServer() {
  auto &engine = PhEngine::getInstance();
  if (!engine.getSubsystem<PhAiServer>())
    engine.registerSubsystem(std::make_unique<PhAiServer>());
  return engine.getSubsystem<PhAiServer>();
}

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

TEST(PhLlmNode, CompletesViaDefaultProvider) {
  auto *server = ensureAiServer();
  server->registerProvider(std::make_shared<MockProvider>());

  {
    PhLlmNode node;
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

  PhEngine::getInstance().finalize();
}

TEST(PhLlmNode, ReportsErrorWhenProviderMissing) {
  ensureAiServer(); // present but no provider named "nope"

  {
    PhLlmNode node;
    node.setProvider("nope");
    node.getInputs()[1]->setValue(PhVariant(std::string("hi")));
    node.getInputs()[0]->setValue(PhVariant(std::string("go")));

    std::string error;
    for (int i = 0; i < 200000 && error.empty(); ++i) {
      node.process();
      error = node.getOutputs()[1]->value().toString();
      std::this_thread::yield();
    }
    EXPECT_NE(error.find("provider not found"), std::string::npos);
    ASSERT_GT(node.getOutputs().size(), 2u);
    EXPECT_TRUE(node.getOutputs()[2]->isExec());
    EXPECT_EQ(node.getOutputs()[2]->value().toInteger(), 1);
    ASSERT_GT(node.getOutputs().size(), 3u);
    EXPECT_TRUE(node.getOutputs()[3]->isExec());
    EXPECT_EQ(node.getOutputs()[3]->value().toInteger(), 1);
  }

  PhEngine::getInstance().finalize();
}
