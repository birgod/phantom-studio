#include "PhOllamaProtocol.hpp"

#include <network/PhHttpServer.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhOllamaProvider.hpp"
#include "PhOllamaSettings.hpp"

#include <atomic>
#include <mutex>
#include <string>
#include <vector>

#include <gtest/gtest.h>

using Json = PhArchive;

namespace {

PhAiRequest conversation() {
  PhAiRequest request;
  request.messages.push_back({PhAiRole::System, "Be brief."});
  PhAiMessage look{PhAiRole::User, "What is this?"};
  look.images.push_back({"image/png", "iVBORw0KGgo="});
  request.messages.push_back(look);
  PhAiMessage calls{PhAiRole::Assistant, ""};
  calls.toolCalls =
      Json::array({Json::object({{"id", "c1"},
                                 {"name", "look_closer"},
                                 {"arguments", Json::object({{"zoom", 2}})}})});
  request.messages.push_back(calls);
  PhAiMessage answer{PhAiRole::Tool, "a cat"};
  answer.toolCallId = "c1";
  request.messages.push_back(answer);
  return request;
}

} // namespace

TEST(PhOllamaProtocol, AConversationIsOllamasMessages) {
  const Json body =
      PhOllamaProtocol::buildChat(conversation(), "qwen3", {}, false);
  EXPECT_EQ(body["model"].asString(), "qwen3");
  EXPECT_FALSE(body["stream"].asBool());
  EXPECT_FALSE(body["think"].asBool());
  const Json &messages = body["messages"];
  ASSERT_EQ(messages.size(), 4u);
  EXPECT_EQ(messages[0]["role"].asString(), "system");
  // A picture is bare base64 on the message, not a data: URL.
  EXPECT_EQ(messages[1]["images"][0].asString(), "iVBORw0KGgo=");
  EXPECT_EQ(messages[2]["tool_calls"][0]["function"]["name"].asString(),
            "look_closer");
  EXPECT_EQ(
      messages[2]["tool_calls"][0]["function"]["arguments"]["zoom"].asInt(), 2);
  // A tool's answer names its tool, found by the call's id.
  EXPECT_EQ(messages[3]["role"].asString(), "tool");
  EXPECT_EQ(messages[3]["tool_name"].asString(), "look_closer");
  EXPECT_FALSE(body.has("options")); // nothing asked beyond Ollama's own
  EXPECT_FALSE(body.has("keep_alive"));
}

TEST(PhOllamaProtocol, WhatOnlyOllamaIsToldIsOnTheRequest) {
  PhAiRequest request = conversation();
  request.temperature = 0.0f;
  request.maxTokens = 200;
  request.schema = Json::fromJson(R"({"type": "object"})");
  request.tools.push_back({"look_closer", "Zooms in.", Json()});
  const Json body =
      PhOllamaProtocol::buildChat(request, "qwen3", {true, 16384, 30}, true);
  EXPECT_TRUE(body["stream"].asBool());
  EXPECT_TRUE(body["think"].asBool());
  EXPECT_EQ(body["options"]["num_ctx"].asInt(), 16384);
  EXPECT_EQ(body["options"]["num_predict"].asInt(), 200);
  EXPECT_EQ(body["options"]["temperature"].asDouble(), 0.0);
  EXPECT_EQ(body["keep_alive"].asString(), "30m");
  EXPECT_EQ(body["format"]["type"].asString(), "object");
  EXPECT_EQ(body["tools"][0]["function"]["name"].asString(), "look_closer");
  EXPECT_EQ(body["tools"][0]["function"]["parameters"]["type"].asString(),
            "object");
  EXPECT_EQ(PhOllamaProtocol::buildChat(request, "qwen3", {false, 0, -1},
                                        false)["keep_alive"]
                .asInt(),
            -1);
}

TEST(PhOllamaProtocol, ARepliesCallsGetIdsAndObjects) {
  const auto reply = PhOllamaProtocol::readChat(Json::fromJson(R"({
    "message": {"role": "assistant", "content": "",
      "tool_calls": [
        {"function": {"name": "a", "arguments": {"x": 1}}},
        {"id": "call_9", "function": {"name": "b", "arguments": "{\"y\": 2}"}}]},
    "done": true, "prompt_eval_count": 12, "eval_count": 3})"));
  ASSERT_TRUE(reply.ok) << reply.errorMessage;
  ASSERT_EQ(reply.message.toolCalls.size(), 2u);
  EXPECT_EQ(reply.message.toolCalls[0]["id"].asString(), "call_0");
  EXPECT_EQ(reply.message.toolCalls[0]["arguments"]["x"].asInt(), 1);
  EXPECT_EQ(reply.message.toolCalls[1]["id"].asString(), "call_9");
  EXPECT_EQ(reply.message.toolCalls[1]["arguments"]["y"].asInt(), 2);
  EXPECT_EQ(reply.promptTokens, 12);
  EXPECT_EQ(reply.completionTokens, 3);

  EXPECT_NE(PhOllamaProtocol::readChat(
                Json::fromJson(R"({"error": "model 'x' not found"})"))
                .errorMessage.find("model 'x' not found"),
            std::string::npos);
  EXPECT_FALSE(PhOllamaProtocol::readChat(Json::fromJson(R"({
    "message": {"role": "assistant", "content": ""},
    "done": true, "done_reason": "length"})"))
                   .ok);
}

TEST(PhOllamaProtocol, AStreamIsHeardAsItIsWrittenWhereverItIsCut) {
  std::string heard;
  PhOllamaProtocol::Stream stream(
      [&](const std::string &delta) { heard += delta; });
  const std::string lines =
      R"({"message": {"role": "assistant", "content": "Hel"}, "done": false})"
      "\n"
      R"({"message": {"role": "assistant", "content": "lo"}, "done": false})"
      "\n"
      R"({"message": {"role": "assistant", "content": "", "tool_calls": [{"function": {"name": "wave", "arguments": {}}}]}, "done": false})"
      "\n"
      R"({"message": {"role": "assistant", "content": ""}, "done": true, "eval_count": 4})";
  // Cut in the middle of lines, as the network does.
  for (size_t at = 0; at < lines.size(); at += 7)
    stream.feed(lines.data() + at, std::min<size_t>(7, lines.size() - at));
  const auto reply = stream.finish();
  ASSERT_TRUE(reply.ok) << reply.errorMessage;
  EXPECT_EQ(heard, "Hello");
  EXPECT_EQ(reply.message.content, "Hello");
  EXPECT_EQ(reply.message.toolCalls[0]["name"].asString(), "wave");
  EXPECT_EQ(reply.completionTokens, 4);
}

// The provider against a stand-in for Ollama: what it sends, how it reads a
// stream, and what it says when Ollama refuses.
TEST(PhOllamaProvider, AsksOllamaAndSaysWhatItRefuses) {
  PhHttpServer server;
  std::mutex mutex;
  std::vector<Json> asked;
  std::atomic<bool> refuseThinking = false;
  server.post("/api/chat", [&](const PhHttpServer::Request &request,
                               PhHttpServer::Reply &reply) {
    const Json body = Json::fromJson(request.body);
    {
      std::lock_guard lock(mutex);
      asked.push_back(body);
    }
    if (body["model"].asString() == "missing") {
      reply.set(404, R"({"error": "model 'missing' not found"})",
                "application/json");
      return;
    }
    if (refuseThinking && body.has("think")) {
      reply.set(400, R"({"error": "\"gemma\" does not support thinking"})",
                "application/json");
      return;
    }
    if (body["stream"].asBool())
      reply.set(
          200,
          R"({"message": {"role": "assistant", "content": "Hi"}, "done": false})"
          "\n"
          R"({"message": {"role": "assistant", "content": " there"}, "done": true})"
          "\n",
          "application/x-ndjson");
    else
      reply.set(
          200,
          R"({"message": {"role": "assistant", "content": "Hi there"}, "done": true})",
          "application/json");
  });
  server.get("/api/tags",
             [](const PhHttpServer::Request &, PhHttpServer::Reply &reply) {
               reply.set(200, R"({"models": [{"name": "qwen3:1.7b"}]})",
                         "application/json");
             });
  ASSERT_TRUE(server.start(PhEndpoint(PhIpAddress::loopback(), 0)));
  PhSettingsServer settings;
  settings.initialize();
  settings.discoverSections();
  auto *ollama = PhSettingsServer::section<PhOllamaSettings>();
  ASSERT_NE(ollama, nullptr);
  ollama->url = "http://127.0.0.1:" + std::to_string(server.port());

  PhOllamaProvider provider;
  EXPECT_EQ(provider.modelNames(), std::vector<std::string>{"qwen3:1.7b"});
  PhAiRequest request;
  request.messages.push_back({PhAiRole::User, "Hello"});

  // No model named: the first it has. The settings' length and keep-alive.
  auto reply = provider.complete(request);
  ASSERT_TRUE(reply.ok) << reply.errorMessage;
  EXPECT_EQ(reply.message.content, "Hi there");
  EXPECT_EQ(asked.back()["model"].asString(), "qwen3:1.7b");
  EXPECT_EQ(asked.back()["options"]["num_ctx"].asInt(), 8192);
  EXPECT_EQ(asked.back()["keep_alive"].asString(), "30m");

  std::string heard;
  reply = provider.complete(
      request, [&](const std::string &delta) { heard += delta + "|"; });
  ASSERT_TRUE(reply.ok) << reply.errorMessage;
  EXPECT_EQ(heard, "Hi| there|");
  EXPECT_EQ(reply.message.content, "Hi there");

  // A model that does not think is asked again without `think`.
  refuseThinking = true;
  const size_t before = asked.size();
  reply = provider.complete(request);
  ASSERT_TRUE(reply.ok) << reply.errorMessage;
  EXPECT_EQ(asked.size(), before + 2);
  EXPECT_FALSE(asked.back().has("think"));

  request.model = "missing";
  reply = provider.complete(request);
  EXPECT_FALSE(reply.ok);
  EXPECT_EQ(reply.errorMessage, "Ollama: model 'missing' not found");

  server.stop();
  ollama->url = "http://127.0.0.1:1";
  reply = provider.complete(request);
  EXPECT_NE(reply.errorMessage.find("ollama serve"), std::string::npos)
      << reply.errorMessage;
}
