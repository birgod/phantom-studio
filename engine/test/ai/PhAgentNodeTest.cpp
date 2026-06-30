#include "PhAgentNode.hpp"
#include "PhAiProvider.hpp"
#include "PhAiServer.hpp"
#include "PhAiTypes.hpp"
#include "PhEngine.hpp"
#include "PhGraphPort.hpp"
#include "PhMcpServer.hpp"
#include "PhVariant.hpp"
#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <thread>

namespace {

// Replies with a final summary, no tools (the agent loop ends immediately).
class MockAgentProvider : public PhAiProvider {
public:
  std::string name() const override { return "mock"; }
  Kind kind() const override { return Kind::Api; }
  bool supportsTools() const override { return true; }
  PhAiResponse complete(const PhAiRequest &) override {
    PhAiResponse r;
    r.ok = true;
    r.message.role = PhAiRole::Assistant;
    r.message.content = "agent done";
    return r;
  }
};

void ensureAiSubsystems() {
  auto &engine = PhEngine::getInstance();
  if (!engine.getSubsystem<PhAiServer>())
    engine.registerSubsystem(std::make_unique<PhAiServer>());
  if (!engine.getSubsystem<PhMcpServer>()) {
    engine.registerSubsystem(std::make_unique<PhMcpServer>());
    engine.getSubsystem<PhMcpServer>()->initialize();
  }
}

} // namespace

TEST(PhAgentNode, RunsAutonomousTurn) {
  ensureAiSubsystems();
  PhEngine::getInstance().getSubsystem<PhAiServer>()->registerProvider(
      std::make_shared<MockAgentProvider>());

  {
    PhAgentNode node;
    node.getInputs()[0]->setValue(PhVariant(std::string("go")));
    node.getInputs()[1]->setValue(PhVariant(std::string("set up the scene")));

    std::string response;
    for (int i = 0; i < 200000 && response.empty(); ++i) {
      node.process();
      response = node.getOutputs()[0]->value().toString();
      std::this_thread::yield();
    }
    EXPECT_EQ(response, "agent done");
  }

  PhEngine::getInstance().finalize();
}
