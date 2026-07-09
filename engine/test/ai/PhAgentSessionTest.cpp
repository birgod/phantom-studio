#include "PhAgentSession.hpp"
#include "PhAiProvider.hpp"
#include "PhAiServer.hpp"
#include "PhAiTypes.hpp"
#include "PhKnowledgeBase.hpp"
#include "PhToolCatalog.hpp"
#include <gtest/gtest.h>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace {

// Requests one tool call on the first turn, then replies with final text once
// it sees the tool result in the history.
class MockToolProvider : public PhAiProvider {
public:
  int calls = 0;
  bool sawToolResult = false;
  bool sawToolSpec = false;

  std::string name() const override { return "mocktool"; }
  Kind kind() const override { return Kind::Api; }
  bool supportsTools() const override { return true; }

  PhAiResponse complete(const PhAiRequest &request) override {
    ++calls;
    sawToolSpec = sawToolSpec || !request.tools.empty();
    for (const auto &m : request.messages)
      if (m.role == PhAiRole::Tool)
        sawToolResult = true;

    PhAiResponse r;
    r.ok = true;
    r.message.role = PhAiRole::Assistant;
    if (calls == 1) {
      nlohmann::json args;
      args["text"] = "hi";
      nlohmann::json call;
      call["id"] = "t1";
      call["name"] = "mock_echo";
      call["arguments"] = args;
      r.message.toolCalls = nlohmann::json::array();
      r.message.toolCalls.push_back(call);
    } else {
      r.message.content = "done";
    }
    return r;
  }
};

// Embeds/retrieves by keyword presence; records the last system message it saw
// so a test can assert the retrieved context was injected.
class RecordingEmbedProvider : public PhAiProvider {
public:
  std::string lastSystem;

  std::string name() const override { return "recording"; }
  Kind kind() const override { return Kind::Api; }
  bool supportsEmbedding() const override { return true; }

  std::vector<float> embed(const std::string &text) override {
    static const char *kw[] = {"cat", "dog"};
    std::vector<float> v(2, 0.0f);
    for (size_t i = 0; i < 2; ++i)
      if (text.find(kw[i]) != std::string::npos)
        v[i] = 1.0f;
    return v;
  }

  PhAiResponse complete(const PhAiRequest &request) override {
    for (const auto &m : request.messages)
      if (m.role == PhAiRole::System)
        lastSystem = m.content;
    PhAiResponse r;
    r.ok = true;
    r.message.role = PhAiRole::Assistant;
    r.message.content = "ok";
    return r;
  }
};

} // namespace

TEST(PhAgentSession, InjectsRetrievedContext) {
  PhAiServer server;
  PhToolCatalog catalog;
  auto provider = std::make_shared<RecordingEmbedProvider>();
  server.registerProvider(provider);

  PhKnowledgeBase kb(provider.get());
  kb.addText("c", "The cat is on the roof.");
  kb.addText("d", "The dog is in the yard.");

  PhAgentSession session(server, catalog);
  session.setKnowledgeBase(&kb, 1);

  bool sawRetrieval = false;
  nlohmann::json retrievalHits;
  session.runTurn("where is the cat?", [&](const PhAgentEvent &e) {
    if (e.type == PhAgentEvent::Type::Retrieval) {
      sawRetrieval = true;
      retrievalHits = e.toolResult;
    }
  });

  EXPECT_TRUE(sawRetrieval); // retrieval event fired
  ASSERT_TRUE(retrievalHits.is_array());
  ASSERT_EQ(retrievalHits.size(), 1u);
  EXPECT_EQ(retrievalHits[0].value("id", std::string()), "c");
  // The retrieved document reached the provider inside the system message.
  EXPECT_NE(provider->lastSystem.find("The cat is on the roof."),
            std::string::npos);
  EXPECT_EQ(provider->lastSystem.find("The dog is in the yard."),
            std::string::npos); // only the top-1 hit was injected
}

TEST(PhAgentSession, NoKnowledgeBaseNoRetrieval) {
  PhAiServer server;
  PhToolCatalog catalog;
  server.registerProvider(std::make_shared<RecordingEmbedProvider>());

  PhAgentSession session(server, catalog);
  bool sawRetrieval = false;
  session.runTurn("hello", [&](const PhAgentEvent &e) {
    if (e.type == PhAgentEvent::Type::Retrieval)
      sawRetrieval = true;
  });
  EXPECT_FALSE(sawRetrieval);
}

TEST(PhAgentSession, ToolUseLoop) {
  PhAiServer server;
  PhToolCatalog catalog;
  auto mock = std::make_shared<MockToolProvider>();
  server.registerProvider(mock);
  catalog.add({"mock_echo", "Echo the text back.",
               nlohmann::json{{"type", "object"}}, [](const nlohmann::json &a) {
                 nlohmann::json o;
                 o["echoed"] = a.value("text", std::string());
                 return o;
               }});

  PhAgentSession session(server, catalog);

  std::vector<PhAgentEvent::Type> types;
  std::string toolCalled, finalText;
  nlohmann::json toolResult;
  session.runTurn("please echo hi", [&](const PhAgentEvent &e) {
    types.push_back(e.type);
    if (e.type == PhAgentEvent::Type::AssistantText)
      finalText = e.text;
    if (e.type == PhAgentEvent::Type::ToolCall)
      toolCalled = e.toolName;
    if (e.type == PhAgentEvent::Type::ToolResult)
      toolResult = e.toolResult;
  });

  EXPECT_EQ(toolCalled, "mock_echo");
  EXPECT_EQ(toolResult.value("echoed", std::string()), "hi");
  EXPECT_EQ(finalText, "done");
  EXPECT_EQ(mock->calls, 2);
  EXPECT_TRUE(mock->sawToolResult); // the tool result was fed back to the model
  EXPECT_TRUE(mock->sawToolSpec);   // catalog tools were offered
  ASSERT_FALSE(types.empty());
  EXPECT_EQ(types.back(), PhAgentEvent::Type::Done);
}

TEST(PhAgentSession, ApprovalRejectSkipsTool) {
  PhAiServer server;
  PhToolCatalog catalog;
  server.registerProvider(std::make_shared<MockToolProvider>());
  bool toolRan = false;
  catalog.add({"mock_echo", "Echo the text back.",
               nlohmann::json{{"type", "object"}}, [&](const nlohmann::json &) {
                 toolRan = true;
                 return nlohmann::json{{"ok", true}};
               }});

  PhAgentSession session(server, catalog);
  std::string approvalAsked;
  session.setApprovalCallback(
      [&](const std::string &name, const nlohmann::json &) {
        approvalAsked = name;
        return false; // reject
      });

  bool sawRejected = false;
  session.runTurn("do it", [&](const PhAgentEvent &e) {
    if (e.type == PhAgentEvent::Type::ToolResult && e.toolError)
      sawRejected = true;
  });

  EXPECT_EQ(approvalAsked, "mock_echo"); // approval was requested
  EXPECT_FALSE(toolRan);                 // handler never executed
  EXPECT_TRUE(sawRejected);              // rejection surfaced as a tool error
}

TEST(PhAgentSession, ReadOnlyToolsBypassApproval) {
  EXPECT_TRUE(PhAgentSession::isReadOnlyTool("scene_objects"));
  EXPECT_TRUE(PhAgentSession::isReadOnlyTool("object_get"));
  EXPECT_TRUE(PhAgentSession::isReadOnlyTool("object_get_many"));
  EXPECT_TRUE(PhAgentSession::isReadOnlyTool("object_describe"));
  EXPECT_FALSE(PhAgentSession::isReadOnlyTool("scene_create_node"));
  EXPECT_FALSE(PhAgentSession::isReadOnlyTool("object_set"));
  EXPECT_FALSE(PhAgentSession::isReadOnlyTool("object_set_many"));
}

TEST(PhAgentSession, ErrorsWithoutProvider) {
  PhAiServer server;
  PhToolCatalog catalog;
  PhAgentSession session(server, catalog);

  PhAgentEvent::Type last = PhAgentEvent::Type::Done;
  bool got = false;
  session.runTurn("hello", [&](const PhAgentEvent &e) {
    last = e.type;
    got = true;
  });

  EXPECT_TRUE(got);
  EXPECT_EQ(last, PhAgentEvent::Type::Error);
}

TEST(PhAiServer, PreservesProviderOrderAndFiltersKind) {
  class MockApiProvider : public MockToolProvider {
  public:
    std::string name() const override { return "api"; }
    Kind kind() const override { return Kind::Api; }
  };
  class MockCliProvider : public MockToolProvider {
  public:
    std::string name() const override { return "cli"; }
    Kind kind() const override { return Kind::CliAgent; }
  };

  PhAiServer server;
  server.registerProvider(std::make_shared<MockApiProvider>());
  server.registerProvider(std::make_shared<MockCliProvider>());

  EXPECT_EQ(server.getProviderNames(),
            (std::vector<std::string>{"api", "cli"}));
  EXPECT_EQ(server.getProviderNames(PhAiProvider::Kind::CliAgent),
            (std::vector<std::string>{"cli"}));
}
