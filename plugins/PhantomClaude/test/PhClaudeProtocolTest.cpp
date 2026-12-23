#include "PhClaudeProtocol.hpp"

#include "PhClaudeModelNodes.hpp"
#include <reflection/PhTypeRegistry.hpp>

#include <algorithm>
#include <string>

#include <gtest/gtest.h>

namespace {
using Json = PhArchive;

Json block(const char *type, const char *member, const char *text) {
  return Json::object({{"type", type}, {member, text}});
}

Json toolUse() {
  return Json::object({{"type", "tool_use"},
                       {"id", "call1"},
                       {"name", "inspect"},
                       {"input", Json::object({{"value", 3}})}});
}

Json reply(const char *stop, Json content) {
  return Json::object({{"stop_reason", stop},
                       {"content", std::move(content)},
                       {"usage", Json::object({{"input_tokens", 120},
                                               {"output_tokens", 40}})}});
}

Json asked(const std::string &model) {
  PhAiRequest request;
  request.model = model;
  request.messages.push_back({PhAiRole::User, "Hello"});
  return PhClaudeProtocol::buildRequest(request, "configured-model");
}
} // namespace

TEST(PhClaudeProtocol, SendsNoSamplingParameters) {
  PhAiRequest request;
  request.messages.push_back({PhAiRole::System, "Be brief"});
  request.messages.push_back({PhAiRole::User, "Hello"});
  request.temperature = 0.2f;
  request.maxTokens = 500;
  const Json body = PhClaudeProtocol::buildRequest(request, "claude-opus-5-6");
  EXPECT_EQ(body["model"], "claude-opus-5-6");
  EXPECT_EQ(body["system"], "Be brief");
  EXPECT_EQ(body["max_tokens"], 500);
  EXPECT_EQ(body["fallbacks"], "default");
  EXPECT_FALSE(body.has("temperature"));
  EXPECT_EQ(asked("")["model"], "configured-model");
}

// The conversation changes behind the thinking (old pictures leave it), which
// these models refuse unless told to drop it.
TEST(PhClaudeProtocol, LetsThinkingGoWhenTheConversationChanged) {
  for (const char *model :
       {"claude-opus-5-6", "claude-opus-5-5", "claude-sonnet-5-6",
        "claude-fable-5-2", "claude-haiku-5-5", "claude-opus-6"}) {
    const Json body = asked(model);
    EXPECT_EQ(body["thinking"]["type"], "adaptive") << model;
    EXPECT_EQ(body["thinking"]["block_binding"]["prefix_mismatch_behavior"],
              "drop_block")
        << model;
    EXPECT_NE(PhClaudeProtocol::betaHeader(model).find(
                  "thinking-binding-controls-2026-08-01"),
              std::string::npos)
        << model;
  }
  // These have no such check, and some of them no adaptive thinking.
  for (const char *model :
       {"claude-opus-5", "claude-opus-5-20260724", "claude-sonnet-5",
        "claude-opus-4-8", "claude-haiku-4-5-20251001", "claude-", "other"}) {
    EXPECT_FALSE(asked(model).has("thinking")) << model;
    EXPECT_EQ(PhClaudeProtocol::betaHeader(model),
              "server-side-fallback-2026-07-01")
        << model;
  }
}

TEST(PhClaudeProtocol, AsksForUpdatesOfTheModelsThatWriteThem) {
  for (const char *model :
       {"claude-opus-5-6", "claude-sonnet-5-5", "claude-fable-5"}) {
    EXPECT_EQ(asked(model)["thinking"]["display"], "updates") << model;
    EXPECT_NE(PhClaudeProtocol::betaHeader(model).find(
                  "thinking-display-updates-2026-08-18"),
              std::string::npos)
        << model;
  }
  EXPECT_FALSE(asked("claude-fable-5")["thinking"].has("block_binding"));
  EXPECT_FALSE(asked("claude-haiku-5-5")["thinking"].has("display"));
}

TEST(PhClaudeProtocol, ReplaysAToolTurnAsItCame) {
  const Json content =
      Json::array({block("thinking", "thinking", ""),
                   block("text", "text", "Looking."),
                   block("thinking", "thinking", "Found it, reading on."),
                   toolUse()});
  const PhAiResponse said =
      PhClaudeProtocol::readResponse(reply("tool_use", content));
  ASSERT_TRUE(said.ok) << said.errorMessage;
  EXPECT_EQ(said.message.content, "Looking.\n\nFound it, reading on.");
  ASSERT_EQ(said.message.toolCalls.size(), 1u);
  EXPECT_EQ(said.message.toolCalls[0]["name"], "inspect");
  EXPECT_EQ(said.promptTokens, 120);
  EXPECT_EQ(said.completionTokens, 40);

  PhAiRequest request;
  request.messages.push_back({PhAiRole::User, "Inspect"});
  request.messages.push_back(
      phAiMessageFromJson(phAiMessageToJson(said.message)));
  PhAiMessage result{PhAiRole::Tool, "value=3"};
  result.toolCallId = "call1";
  request.messages.push_back(result);
  const Json body = PhClaudeProtocol::buildRequest(request, "claude-opus-5-6");
  ASSERT_EQ(body["messages"].size(), 3u);
  EXPECT_EQ(body["messages"][1]["content"], content);
  EXPECT_EQ(body["messages"][2]["role"], "user");
  EXPECT_EQ(body["messages"][2]["content"][0]["tool_use_id"], "call1");
}

TEST(PhClaudeProtocol, PutsDocumentsOnlyInWhatThePersonSaid) {
  PhAiRequest request;
  request.messages.push_back({PhAiRole::User, "Read this"});
  request.messages.back().documents.push_back(
      {"application/pdf", "encoded", "paper.pdf"});
  request.messages.push_back({PhAiRole::Assistant, "Read"});
  request.messages.back().documents.push_back(
      {"application/pdf", "encoded", "paper.pdf"});
  const Json body = PhClaudeProtocol::buildRequest(request, "claude-opus-5-6");
  EXPECT_EQ(body["messages"][0]["content"][0]["type"], "document");
  EXPECT_EQ(body["messages"][1]["content"], "Read");
}

// Nothing of a reply that ended early may run or be read as an answer.
TEST(PhClaudeProtocol, RefusesRepliesThatEndedEarly) {
  const Json cut = reply("max_tokens", Json::array({toolUse()}));
  EXPECT_FALSE(PhClaudeProtocol::readResponse(cut).ok);

  const Json missed = reply("schema_enforcement_failed",
                            Json::array({block("text", "text", "{\"a\":")}));
  EXPECT_TRUE(PhClaudeProtocol::missedSchema(missed));
  EXPECT_FALSE(PhClaudeProtocol::readResponse(missed).ok);

  Json refused = reply("refusal", Json::array());
  refused["stop_details"] = Json::object({{"explanation", "not this"}});
  EXPECT_EQ(PhClaudeProtocol::readResponse(refused).errorMessage,
            "Claude declined the request: not this");
  EXPECT_FALSE(PhClaudeProtocol::readResponse(Json()).ok);

  // Words cut short are still words.
  const PhAiResponse words = PhClaudeProtocol::readResponse(
      reply("max_tokens", Json::array({block("text", "text", "Half an")})));
  EXPECT_TRUE(words.ok);
  EXPECT_EQ(words.message.content, "Half an");
}

TEST(PhClaudeProtocol, OffersTheDefaultModel) {
  const auto &models = PhClaudeProtocol::knownModels();
  EXPECT_NE(std::ranges::find(models, PhClaudeProtocol::kDefaultModel),
            models.end());
}

TEST(PhClaudeModelNodes, AskForALengthButNoTemperature) {
  auto *type = PhTypeRegistry::getType<PhClaudeModelNode>();
  ASSERT_TRUE(type);
  EXPECT_TRUE(type->findProperty("maxTokens"));
  EXPECT_FALSE(type->findProperty("temperature"));
}
