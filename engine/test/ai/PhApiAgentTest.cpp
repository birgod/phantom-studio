#include "ai/PhApiAgent.hpp"

#include "ai/PhAiProvider.hpp"
#include "ai/PhAiServer.hpp"
#include "ai/PhAiTypes.hpp"
#include "ai/PhChatModel.hpp"
#include "ai/PhEmbedder.hpp"
#include "ai/PhKnowledgeBase.hpp"
#include "ai/PhToolCatalog.hpp"
#include "PhTestProviders.hpp"

#include <chrono>
#include <memory>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

// Requests one tool call on the first turn, then replies with final text once
// it sees the tool result in the history.
class MockToolProvider : public PhAiProvider {
public:
  int calls = 0;
  bool sawToolResult = false;
  bool sawToolSpec = false;

  std::string name() const override { return "mocktool"; }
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
      PhArchive args;
      args["text"] = "hi";
      PhArchive call;
      call["id"] = "t1";
      call["name"] = "mock_echo";
      call["arguments"] = args;
      r.message.toolCalls = PhArchive::array();
      r.message.toolCalls.push(call);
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

TEST(PhApiAgent, InjectsRetrievedContext) {
  PhTestProviders providers;
  PhAiServer server;
  PhToolCatalog catalog;
  auto provider = std::make_shared<RecordingEmbedProvider>();
  providers.add(provider);

  PhKnowledgeBase kb(phEmbedder(provider));
  kb.addText("c", "The cat is on the roof.");
  kb.addText("d", "The dog is in the yard.");

  PhApiAgent session(catalog);
  session.setChatModel(phChatModel(server.findDefaultProvider(), {}));
  session.setKnowledgeBase(&kb, 1);

  bool sawRetrieval = false;
  PhArchive retrievalHits;
  session.runTurn("where is the cat?", [&](const PhAgentEvent &e) {
    if (e.type == PhAgentEvent::Type::Retrieval) {
      sawRetrieval = true;
      retrievalHits = e.toolResult;
    }
  });

  EXPECT_TRUE(sawRetrieval); // retrieval event fired
  ASSERT_TRUE(retrievalHits.isArray());
  ASSERT_EQ(retrievalHits.size(), 1u);
  EXPECT_EQ(retrievalHits[0].value("id", std::string()), "c");
  // The retrieved document reached the provider inside the system message.
  EXPECT_NE(provider->lastSystem.find("The cat is on the roof."),
            std::string::npos);
  EXPECT_EQ(provider->lastSystem.find("The dog is in the yard."),
            std::string::npos); // only the top-1 hit was injected
}

TEST(PhApiAgent, NoKnowledgeBaseNoRetrieval) {
  PhTestProviders providers;
  PhAiServer server;
  PhToolCatalog catalog;
  providers.add(std::make_shared<RecordingEmbedProvider>());

  PhApiAgent session(catalog);
  session.setChatModel(phChatModel(server.findDefaultProvider(), {}));
  bool sawRetrieval = false;
  session.runTurn("hello", [&](const PhAgentEvent &e) {
    if (e.type == PhAgentEvent::Type::Retrieval)
      sawRetrieval = true;
  });
  EXPECT_FALSE(sawRetrieval);
}

TEST(PhApiAgent, ToolUseLoop) {
  PhTestProviders providers;
  PhAiServer server;
  PhToolCatalog catalog;
  auto mock = std::make_shared<MockToolProvider>();
  providers.add(mock);
  catalog.add({"mock_echo", "Echo the text back.",
               PhArchive::object({{"type", "object"}}), [](const PhArchive &a) {
                 PhArchive o;
                 o["echoed"] = a.value("text", std::string());
                 return o;
               }});

  PhApiAgent session(catalog);
  session.setChatModel(phChatModel(server.findDefaultProvider(), {}));

  std::vector<PhAgentEvent::Type> types;
  std::string toolCalled, finalText;
  PhArchive toolResult;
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

TEST(PhApiAgent, ApprovalRejectSkipsTool) {
  PhTestProviders providers;
  PhAiServer server;
  PhToolCatalog catalog;
  providers.add(std::make_shared<MockToolProvider>());
  bool toolRan = false;
  catalog.add({"mock_echo", "Echo the text back.",
               PhArchive::object({{"type", "object"}}), [&](const PhArchive &) {
                 toolRan = true;
                 return PhArchive::object({{"ok", true}});
               }});

  PhApiAgent session(catalog);
  session.setChatModel(phChatModel(server.findDefaultProvider(), {}));
  std::string approvalAsked;
  session.setApprovalCallback([&](const PhAgentToolUse &use) {
    approvalAsked = use.name;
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

TEST(PhApiAgent, ReadOnlyToolsBypassApproval) {
  PhTestProviders providers;
  PhAiServer server;
  PhToolCatalog catalog;
  providers.add(std::make_shared<MockToolProvider>());
  bool toolRan = false;
  PhToolCatalog::Tool tool{"mock_echo", "Echo the text back.",
                           PhArchive::object({{"type", "object"}}),
                           [&](const PhArchive &) {
                             toolRan = true;
                             return PhArchive::object({{"ok", true}});
                           }};
  tool.readOnly = true;
  catalog.add(tool);

  PhApiAgent session(catalog);
  session.setChatModel(phChatModel(server.findDefaultProvider(), {}));
  bool asked = false;
  session.setApprovalCallback([&](const PhAgentToolUse &) {
    asked = true;
    return false;
  });
  session.runTurn("do it", nullptr);

  EXPECT_FALSE(asked);
  EXPECT_TRUE(toolRan);
  EXPECT_EQ(catalog.listJson()[0]["annotations"]["readOnlyHint"], true);
}

TEST(PhApiAgent, CatalogDeclaresWhichToolsOnlyRead) {
  PhToolCatalog catalog;
  catalog.installReflectionTools();
  catalog.installCommandTools();
  EXPECT_TRUE(catalog.isReadOnly("object_describe"));
  EXPECT_TRUE(catalog.isReadOnly("object_get_many"));
  EXPECT_FALSE(catalog.isReadOnly("command_execute"));
  EXPECT_FALSE(catalog.isReadOnly("object_set"));
  EXPECT_FALSE(catalog.isReadOnly("no_such_tool"));
}

TEST(PhApiAgent, PairsToolResultsWithTheirCall) {
  PhTestProviders providers;
  PhAiServer server;
  PhToolCatalog catalog;
  providers.add(std::make_shared<MockToolProvider>());
  catalog.add({"mock_echo", "", PhArchive::object({{"type", "object"}}),
               [](const PhArchive &) { return PhArchive(); }});

  PhApiAgent agent(catalog);
  agent.setChatModel(phChatModel(server.findDefaultProvider(), {}));
  std::string callId, resultId;
  agent.runTurn("echo", [&](const PhAgentEvent &e) {
    if (e.type == PhAgentEvent::Type::ToolCall)
      callId = e.toolId;
    if (e.type == PhAgentEvent::Type::ToolResult)
      resultId = e.toolId;
  });
  EXPECT_EQ(callId, "t1");
  EXPECT_EQ(resultId, "t1");
}

// Cancelling while a tool waits for approval runs nothing further, and leaves
// a history the provider accepts: every call answered.
TEST(PhApiAgent, CancelAnswersEveryCallAndStops) {
  PhTestProviders providers;
  PhAiServer server;
  PhToolCatalog catalog;
  auto mock = std::make_shared<MockToolProvider>();
  providers.add(mock);
  bool toolRan = false;
  catalog.add({"mock_echo", "", PhArchive::object({{"type", "object"}}),
               [&](const PhArchive &) {
                 toolRan = true;
                 return PhArchive();
               }});

  PhApiAgent agent(catalog);
  agent.setChatModel(phChatModel(server.findDefaultProvider(), {}));
  agent.setApprovalCallback([&](const PhAgentToolUse &) {
    agent.cancel();
    return true;
  });
  bool done = false;
  agent.runTurn("echo", [&](const PhAgentEvent &e) {
    done = done || e.type == PhAgentEvent::Type::Done;
  });

  EXPECT_EQ(mock->calls, 1);
  EXPECT_FALSE(done);
  // Approved before the cancel landed, so the tool itself still ran once.
  EXPECT_TRUE(toolRan);
  ASSERT_EQ(agent.history().size(), 3u);
  EXPECT_EQ(agent.history().back().role, PhAiRole::Tool);
}

// Waits for its request to be stopped, as a provider's HTTP request does.
class StoppedProvider : public PhAiProvider {
public:
  std::string name() const override { return "stopped"; }

  PhAiResponse complete(const PhAiRequest &request) override {
    for (int i = 0; i < 500 && !request.stop.stop_requested(); ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    PhAiResponse r;
    r.errorMessage = "Canceled";
    return r;
  }
};

// cancel() from another thread ends the model's request, not only what
// comes after it.
TEST(PhApiAgent, CancelEndsTheRequestInFlight) {
  PhTestProviders providers;
  PhAiServer server;
  PhToolCatalog catalog;
  providers.add(std::make_shared<StoppedProvider>());
  PhApiAgent agent(catalog);
  agent.setChatModel(phChatModel(server.findDefaultProvider(), {}));
  std::thread canceller([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    agent.cancel();
  });
  bool errored = false;
  const auto start = std::chrono::steady_clock::now();
  agent.runTurn("hello", [&](const PhAgentEvent &e) {
    errored = errored || e.type == PhAgentEvent::Type::Error;
  });
  canceller.join();
  EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(3));
  EXPECT_FALSE(errored);
}

TEST(PhApiAgent, HistorySurvivesSaveAndRestore) {
  PhTestProviders providers;
  PhAiServer server;
  PhToolCatalog catalog;
  providers.add(std::make_shared<MockToolProvider>());
  catalog.add({"mock_echo", "", PhArchive::object({{"type", "object"}}),
               [](const PhArchive &) { return PhArchive(); }});

  PhApiAgent first(catalog);
  first.setChatModel(phChatModel(server.findDefaultProvider(), {}));
  first.runTurn("echo", nullptr);
  const PhArchive state = PhArchive::fromJson(first.saveState().toJson());

  PhApiAgent second(catalog);
  second.setChatModel(phChatModel(server.findDefaultProvider(), {}));
  second.restoreState(state);
  ASSERT_EQ(second.history().size(), first.history().size());
  EXPECT_EQ(second.history()[1].toolCalls, first.history()[1].toolCalls);
  EXPECT_EQ(second.history()[2].toolCallId, "t1");

  // What a provider needs replayed verbatim survives too.
  PhAiMessage message{PhAiRole::Assistant, "hi"};
  message.providerContent = PhArchive::array({PhArchive::object(
      {{"type", "thinking"}, {"thinking", ""}, {"signature", "sig"}})});
  const PhAiMessage back = phAiMessageFromJson(
      PhArchive::fromJson(phAiMessageToJson(message).toJson()));
  EXPECT_EQ(back.providerContent, message.providerContent);
}

TEST(PhApiAgent, ErrorsWithoutAModel) {
  PhTestProviders providers;
  PhAiServer server;
  PhToolCatalog catalog;
  PhApiAgent session(catalog);
  session.setChatModel(phChatModel(server.findDefaultProvider(), {}));

  PhAgentEvent::Type last = PhAgentEvent::Type::Done;
  bool got = false;
  session.runTurn("hello", [&](const PhAgentEvent &e) {
    last = e.type;
    got = true;
  });

  EXPECT_TRUE(got);
  EXPECT_EQ(last, PhAgentEvent::Type::Error);
}

TEST(PhAiServer, PreservesProviderOrder) {
  class First : public MockToolProvider {
  public:
    std::string name() const override { return "first"; }
  };
  class Second : public MockToolProvider {
  public:
    std::string name() const override { return "second"; }
  };

  PhTestProviders providers;
  PhAiServer server;
  providers.add(std::make_shared<First>());
  providers.add(std::make_shared<Second>());

  EXPECT_EQ(server.providerNames(),
            (std::vector<std::string>{"first", "second"}));
}

// A tool that draws answers with an image; the provider receives it as an
// image, not as base64 inside the text.
TEST(PhApiAgent, ToolImagesReachTheProviderAsImages) {
  class ImageReader : public MockToolProvider {
  public:
    std::vector<PhAiImage> images;
    std::string text;
    PhAiResponse complete(const PhAiRequest &request) override {
      for (const auto &m : request.messages)
        if (m.role == PhAiRole::Tool) {
          images = m.images;
          text = m.content;
        }
      return MockToolProvider::complete(request);
    }
  };
  PhTestProviders providers;
  PhAiServer server;
  PhToolCatalog catalog;
  auto provider = std::make_shared<ImageReader>();
  providers.add(provider);
  catalog.add(
      {"mock_echo", "", PhArchive::object({{"type", "object"}}),
       [](const PhArchive &) {
         return PhArchive::object(
             {{"content",
               PhArchive::array(
                   {PhArchive::object({{"type", "text"}, {"text", "mapping"}}),
                    PhArchive::object({{"type", "image"},
                                       {"data", "iVBORw0"},
                                       {"mimeType", "image/png"}})})}});
       }});

  PhApiAgent agent(catalog);
  agent.setChatModel(phChatModel(server.findDefaultProvider(), {}));
  agent.runTurn("draw", nullptr);
  ASSERT_EQ(provider->images.size(), 1u);
  EXPECT_EQ(provider->images[0].mimeType, "image/png");
  EXPECT_EQ(provider->images[0].base64, "iVBORw0");
  EXPECT_EQ(provider->text, "mapping");
}
