#include "PhOpenAIProtocol.hpp"

#include <PhEngine.hpp>
#include <ai/PhAiServer.hpp>
#include <ai/PhApiAgent.hpp>
#include <ai/PhChatModel.hpp>
#include <ai/PhToolCatalog.hpp>
#include <codec/PhCodecs.hpp>
#include <network/PhEndpoint.hpp>
#include <network/PhHttpServer.hpp>
#include <network/PhIpAddress.hpp>
#include <reflection/PhReflection.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhOpenAIModelNodes.hpp"
#include "PhOpenAIProvider.hpp"
#include "PhOpenAISettings.hpp"
#include "PhOpenAISpeechNodes.hpp"
#include "PhTestProviders.hpp"

#include <cstdlib>
#include <memory>

#include <gtest/gtest.h>

namespace {
// A WAV file of interleaved samples, in a string.
std::string wavBytes(const float *samples, size_t frames, int channels,
                     int rate) {
  PhByteArray bytes;
  PhEncodeAudio({samples, frames, channels, rate}, "wav", bytes);
  return {reinterpret_cast<const char *>(bytes.data()), bytes.size()};
}

using Json = PhArchive;

Json textItem(const std::string &text) {
  return Json::object(
      {{"type", "message"},
       {"id", "msg_1"},
       {"role", "assistant"},
       {"status", "completed"},
       {"content",
        Json::array({Json::object({{"type", "output_text"},
                                   {"text", text},
                                   {"annotations", Json::array()}})})}});
}

Json reasoningItem() {
  return Json::object({{"type", "reasoning"},
                       {"id", "rs_1"},
                       {"summary", Json::array()},
                       {"encrypted_content", "opaque"}});
}

Json functionItem() {
  return Json::object({{"type", "function_call"},
                       {"id", "fc_1"},
                       {"call_id", "call_1"},
                       {"name", "render"},
                       {"arguments", R"({"width":640})"},
                       {"status", "completed"}});
}

Json completed(Json output) {
  return Json::object(
      {{"status", "completed"},
       {"error", nullptr},
       {"output", std::move(output)},
       {"usage", Json::object({{"input_tokens", 42}, {"output_tokens", 17}})}});
}

class ScriptedOpenAIProvider : public PhOpenAIProvider {
public:
  std::vector<Json> requests;
  std::vector<Json> responses;

  PhAiResponse complete(const PhAiRequest &request) override {
    requests.push_back(PhOpenAIProtocol::buildRequest(request, "test-model"));
    return PhOpenAIProtocol::readResponse(responses.at(requests.size() - 1));
  }
};
} // namespace

TEST(PhOpenAIProtocol, SendsDocumentsAndImagesWithTheirContentTypes) {
  PhAiRequest request;
  PhAiMessage user{PhAiRole::User, "Read the diagram"};
  user.documents.push_back({"application/pdf", "cGRm", "diagram.pdf"});
  user.images.push_back({"image/png", "cG5n"});
  request.messages.push_back(user);
  const auto body = PhOpenAIProtocol::buildRequest(request, "test-model");
  const auto &content = body["input"][0]["content"];
  ASSERT_EQ(content.size(), 3u);
  EXPECT_EQ(
      content[0],
      (Json::object({{"type", "input_file"},
                     {"filename", "diagram.pdf"},
                     {"file_data", "data:application/pdf;base64,cGRm"}})));
  EXPECT_EQ(content[1],
            (Json::object({{"type", "input_image"},
                           {"image_url", "data:image/png;base64,cG5n"}})));
  EXPECT_EQ(content[2]["text"], user.content);
  EXPECT_TRUE(PhOpenAIProvider().supportsDocuments());
}

TEST(PhOpenAIProtocol, PreservesTextOnlyToolResultsAndImageOnlyResults) {
  PhAiRequest request;
  PhAiMessage tool{PhAiRole::Tool, "error: rejected by user"};
  tool.toolCallId = "call_text";
  request.messages.push_back(tool);
  tool.content.clear();
  tool.toolCallId = "call_image";
  tool.images.push_back({"image/jpeg", "aW1n"});
  request.messages.push_back(tool);
  const auto input =
      PhOpenAIProtocol::buildRequest(request, "test-model")["input"];
  ASSERT_EQ(input.size(), 2u);
  EXPECT_EQ(input[0]["output"], "error: rejected by user");
  EXPECT_EQ(input[0]["call_id"], "call_text");
  EXPECT_EQ(input[1]["call_id"], "call_image");
  ASSERT_EQ(input[1]["output"].size(), 1u);
  EXPECT_EQ(input[1]["output"][0]["type"], "input_image");
}

TEST(PhOpenAIProtocol, UsesApiDefaultsAndPreservesExplicitRequestOptions) {
  PhAiRequest request;
  request.messages = {{PhAiRole::System, "First"},
                      {PhAiRole::System, "Second"},
                      {PhAiRole::User, "hello"}};
  auto body = PhOpenAIProtocol::buildRequest(request, "configured-model");
  EXPECT_EQ(body["model"], "configured-model");
  EXPECT_EQ(body["instructions"], "First\nSecond");
  ASSERT_EQ(body["input"].size(), 1u);
  EXPECT_FALSE(body.has("temperature"));
  EXPECT_FALSE(body.has("max_output_tokens"));
  EXPECT_EQ(body["store"], false);
  EXPECT_EQ(body["include"], Json::array({"reasoning.encrypted_content"}));

  request.model = "requested-model";
  request.temperature = 0.5f;
  request.maxTokens = 4096;
  request.tools.push_back(
      {"render", "Render a scene", Json::object({{"type", "object"}})});
  body = PhOpenAIProtocol::buildRequest(request, "configured-model");
  EXPECT_EQ(body["model"], "requested-model");
  EXPECT_EQ(body["temperature"], 0.5);
  EXPECT_EQ(body["max_output_tokens"], 4096);
  EXPECT_EQ(body["tools"][0]["name"], "render");
  EXPECT_EQ(body["tools"][0]["strict"], false);
}

TEST(PhOpenAIProtocol, ReplaysAllOutputInOrderAfterSerialization) {
  for (bool withCall : {false, true}) {
    Json output = Json::array({reasoningItem(), textItem("Looking at it")});
    if (withCall)
      output.push(functionItem());
    const auto response = PhOpenAIProtocol::readResponse(completed(output));
    ASSERT_TRUE(response.ok) << response.errorMessage;
    EXPECT_EQ(response.message.content, "Looking at it");
    EXPECT_EQ(response.promptTokens, 42);
    EXPECT_EQ(response.completionTokens, 17);
    EXPECT_EQ(response.message.providerContent, output);
    if (withCall) {
      ASSERT_EQ(response.message.toolCalls.size(), 1u);
      EXPECT_EQ(response.message.toolCalls[0]["id"], "call_1");
      EXPECT_EQ(response.message.toolCalls[0]["arguments"],
                (Json::object({{"width", 640}})));
    }
    PhAiRequest next;
    next.messages.push_back(phAiMessageFromJson(
        Json::fromJson(phAiMessageToJson(response.message).toJson())));
    EXPECT_EQ(PhOpenAIProtocol::buildRequest(next, "test-model")["input"],
              output);
  }
}

TEST(PhOpenAIProtocol, BuildsProviderNeutralAssistantToolCalls) {
  PhAiMessage assistant{PhAiRole::Assistant, "Rendering"};
  assistant.toolCalls = Json::array(
      {Json::object({{"id", "call_1"},
                     {"name", "render"},
                     {"arguments", Json::object({{"width", 640}})}})});
  PhAiRequest request;
  request.messages.push_back(assistant);
  const auto input =
      PhOpenAIProtocol::buildRequest(request, "test-model")["input"];
  ASSERT_EQ(input.size(), 2u);
  EXPECT_EQ(input[0]["content"], "Rendering");
  EXPECT_EQ(input[1]["type"], "function_call");
  EXPECT_EQ(Json::fromJson(input[1]["arguments"].asString()),
            (Json::object({{"width", 640}})));
}

TEST(PhOpenAIProtocol, RejectsIncompleteAndFailedResponsesBeforeExposingCalls) {
  for (const auto &status :
       {"incomplete", "failed", "cancelled", "in_progress", "queued"}) {
    auto json = completed(Json::array({functionItem()}));
    json["status"] = status;
    json["incomplete_details"] =
        Json::object({{"reason", "max_output_tokens"}});
    const auto response = PhOpenAIProtocol::readResponse(json);
    EXPECT_FALSE(response.ok);
    EXPECT_TRUE(response.message.toolCalls.empty());
    EXPECT_NE(response.errorMessage.find(status), std::string::npos);
  }
  const auto response = PhOpenAIProtocol::readResponse(
      Json::object({{"status", "failed"},
                    {"error", Json::object({{"message", "server error"}})}}));
  EXPECT_FALSE(response.ok);
  EXPECT_NE(response.errorMessage.find("server error"), std::string::npos);
}

TEST(PhOpenAIProtocol, ReportsRefusalAndMalformedResponses) {
  auto refusal = textItem("");
  refusal["content"] = Json::array(
      {Json::object({{"type", "refusal"}, {"refusal", "Cannot assist"}})});
  const auto response =
      PhOpenAIProtocol::readResponse(completed(Json::array({refusal})));
  EXPECT_FALSE(response.ok);
  EXPECT_NE(response.errorMessage.find("Cannot assist"), std::string::npos);
  for (const auto &json :
       {Json(), Json::array(), Json::object({{"status", "completed"}}),
        completed(Json::array()), completed(Json::object()),
        completed(Json::array({reasoningItem()}))}) {
    const auto invalid = PhOpenAIProtocol::readResponse(json);
    EXPECT_FALSE(invalid.ok);
    EXPECT_FALSE(invalid.errorMessage.empty());
  }
}

TEST(PhOpenAIProtocol, NeverReplacesInvalidToolArgumentsWithAnEmptyObject) {
  for (const auto &arguments : {"{", "[]", "null", "42"}) {
    auto call = functionItem();
    call["arguments"] = arguments;
    const auto response =
        PhOpenAIProtocol::readResponse(completed(Json::array({call})));
    EXPECT_FALSE(response.ok);
    EXPECT_TRUE(response.message.toolCalls.empty());
  }
}

TEST(PhOpenAIProtocol, AgentLoopCarriesPdfToolImagesAndRestoredReasoning) {
  PhTestProviders providers;
  PhAiServer server;
  PhToolCatalog catalog;
  auto provider = std::make_shared<ScriptedOpenAIProvider>();
  const Json firstOutput =
      Json::array({reasoningItem(), textItem("Rendering"), functionItem()});
  provider->responses = {completed(firstOutput),
                         completed(Json::array({textItem("Done")})),
                         completed(Json::array({textItem("Continued")}))};
  providers.add(provider);
  catalog.add(
      {"render", "Render a scene", Json::object({{"type", "object"}}),
       [](const Json &args) {
         EXPECT_EQ(args["width"], 640);
         return Json::object(
             {{"content", Json::array({Json::object({{"type", "text"},
                                                     {"text", "Scene view"}}),
                                       Json::object({{"type", "image"},
                                                     {"mimeType", "image/png"},
                                                     {"data", "cG5n"}})})}});
       },
       true});
  PhApiAgent agent(catalog);
  agent.setChatModel(phChatModel(server.findDefaultProvider(), {}));
  ASSERT_TRUE(agent.acceptsDocuments());
  PhAgentTurn turn;
  turn.message = "Compare this PDF with the scene";
  PhAgentAttachment pdf;
  pdf.kind = PhAgentAttachment::Kind::Document;
  pdf.name = "scene.pdf";
  pdf.mimeType = "application/pdf";
  pdf.base64 = "cGRm";
  turn.attachments.push_back(pdf);
  auto checkEvent = [](const PhAgentEvent &event) {
    EXPECT_NE(event.type, PhAgentEvent::Type::Error) << event.text;
  };
  agent.runTurn(turn, checkEvent);
  ASSERT_EQ(provider->requests.size(), 2u);
  EXPECT_EQ(provider->requests[0]["input"][0]["content"][0]["type"],
            "input_file");
  const auto secondInput = provider->requests[1]["input"];
  ASSERT_EQ(secondInput.size(), 5u);
  for (size_t i = 0; i < firstOutput.size(); ++i)
    EXPECT_EQ(secondInput[i + 1], firstOutput[i]);
  EXPECT_EQ(secondInput[4]["call_id"], "call_1");
  EXPECT_EQ(secondInput[4]["output"][0]["type"], "input_image");
  EXPECT_EQ(secondInput[4]["output"][1]["text"], "Scene view");

  PhApiAgent resumed(catalog);
  resumed.setChatModel(phChatModel(server.findDefaultProvider(), {}));
  resumed.restoreState(Json::fromJson(agent.saveState().toJson()));
  resumed.runTurn("Continue", checkEvent);
  ASSERT_EQ(provider->requests.size(), 3u);
  const auto &restored = provider->requests[2]["input"];
  for (size_t i = 0; i < secondInput.size(); ++i)
    EXPECT_EQ(restored[i], secondInput[i]);
}

// The recording goes up as a file in a form, its bytes as they are.
TEST(PhOpenAIProtocol, SendsSpeechAsAFormWithTheRecordingInIt) {
  std::vector<float> samples = {0.0f, 0.5f};
  PhOpenAIProtocol::Transcription request;
  request.language = "ja";
  request.prompt = "Phantom Studio";
  const auto form =
      PhOpenAIProtocol::buildTranscription(samples, 16000, request, "XYZ");
  ASSERT_TRUE(form);
  EXPECT_EQ(form->contentType, "multipart/form-data; boundary=XYZ");
  const auto has = [&](const std::string &part) {
    return form->body.find(part) != std::string::npos;
  };
  EXPECT_TRUE(has("name=\"model\"\r\n\r\ngpt-4o-mini-transcribe\r\n"));
  EXPECT_TRUE(has("name=\"language\"\r\n\r\nja\r\n"));
  EXPECT_TRUE(has("name=\"prompt\"\r\n\r\nPhantom Studio\r\n"));
  // The recording goes up as a WAV file, its bytes as they are.
  const std::string wav = wavBytes(samples.data(), 2, 1, 16000);
  EXPECT_TRUE(has("filename=\"speech.wav\"\r\nContent-Type: audio/wav\r\n\r\n" +
                  wav + "\r\n--XYZ--\r\n"));

  EXPECT_FALSE(PhOpenAIProtocol::buildTranscription({}, 16000, request, "XYZ"));

  const PhAiResponse heard = PhOpenAIProtocol::readTranscription(
      Json::object({{"text", "konnichiwa"}}));
  ASSERT_TRUE(heard.ok);
  EXPECT_EQ(heard.message.content, "konnichiwa");
  EXPECT_FALSE(
      PhOpenAIProtocol::readTranscription(Json::object({{"error", "x"}})).ok);
}

// Text to speech: raw PCM, the default model and its best voice, and
// instructions only to a model that takes them.
TEST(PhOpenAIProtocolTest, AsksForSpeechAsRawPcm) {
  PhOpenAIProtocol::Speech request;
  request.text = "Hello there.";
  Json body = PhOpenAIProtocol::buildSpeech(request);
  EXPECT_EQ(body["model"], "gpt-4o-mini-tts");
  EXPECT_EQ(body["voice"], "marin");
  EXPECT_EQ(body["input"], "Hello there.");
  EXPECT_EQ(body["response_format"], "pcm");
  EXPECT_FALSE(body.has("speed")); // the voice's own
  EXPECT_FALSE(body.has("instructions"));

  request.instructions = "cheerfully";
  request.speed = 9.0f;
  body = PhOpenAIProtocol::buildSpeech(request);
  EXPECT_EQ(body["instructions"], "cheerfully");
  EXPECT_FLOAT_EQ(body["speed"].as<float>(), 4.0f); // as far as it goes

  request.model = "tts-1";
  body = PhOpenAIProtocol::buildSpeech(request);
  EXPECT_FALSE(body.has("instructions")); // tts-1 does not take them
  EXPECT_EQ(body["voice"], "alloy");      // nor has marin
}

TEST(PhOpenAIProtocolTest, EachSpeechModelHasItsVoices) {
  const auto all = PhOpenAIProtocol::speechVoices("gpt-4o-mini-tts");
  const auto fewer = PhOpenAIProtocol::speechVoices("tts-1-hd");
  EXPECT_EQ(all.size(), 13u);
  EXPECT_EQ(fewer.size(), 9u);
  EXPECT_EQ(all.front().name, "Marin");
  for (const auto &voice : fewer)
    EXPECT_NE(voice.id, "ballad");
  EXPECT_EQ(
      PhOpenAIProtocol::readError(R"({"error": {"message": "Invalid voice"}})"),
      "Invalid voice");
  EXPECT_EQ(PhOpenAIProtocol::readError("gateway timeout"), "gateway timeout");
}

// The whole way, against a server with the same API: what it streams back is
// handed on as it arrives, as samples at 24 kHz; no key is needed there.
TEST(PhOpenAISpeech, StreamsWhatTheServerSays) {
  PhHttpServer server;
  Json asked;
  server.post("/v1/audio/speech", [&](const PhHttpServer::Request &request,
                                      PhHttpServer::Reply &reply) {
    asked = Json::fromJson(request.body);
    if (asked.value("voice", std::string()) == "nobody") {
      reply.set(400, R"({"error": {"message": "Invalid voice"}})",
                "application/json");
      return;
    }
    // One second of a value that says where it is: sample i is i % 100.
    std::string pcm;
    for (int i = 0; i < 24000; ++i) {
      const auto value = static_cast<int16_t>((i % 100) * 100);
      pcm.push_back(static_cast<char>(value & 0xFF));
      pcm.push_back(static_cast<char>((value >> 8) & 0xFF));
    }
    reply.set(200, pcm, "audio/pcm");
  });
  ASSERT_TRUE(server.start(PhEndpoint(PhIpAddress::loopback(), 0)));

  PhSettingsServer settings;
  settings.initialize();
  settings.discoverSections();
  auto *openai = PhSettingsServer::section<PhOpenAISettings>();
  ASSERT_NE(openai, nullptr);
  openai->apiKey.clear();
  openai->baseUrl = "http://127.0.0.1:" + std::to_string(server.port());

  // Through the node, as a Text to Speech node has it.
  PhOpenAIVoiceNode node;
  node.setVoice("coral");
  node.setInstructions("softly");
  EXPECT_NE(node.voiceChoices().find("\ncoral\tCoral"), std::string::npos);
  EXPECT_TRUE(node.takesInstructions());
  auto voice = node.synthesizer();
  std::vector<float> heard;
  int pieces = 0;
  const auto response = voice->synthesize(
      "Hello.", [&](std::span<const float> samples, int sampleRate) {
        EXPECT_EQ(sampleRate, 24000);
        heard.insert(heard.end(), samples.begin(), samples.end());
        ++pieces;
        return true;
      });
  ASSERT_TRUE(response.ok) << response.errorMessage;
  EXPECT_EQ(asked["voice"], "coral");
  EXPECT_EQ(asked["input"], "Hello.");
  EXPECT_EQ(asked["instructions"], "softly");
  ASSERT_EQ(heard.size(), 24000u);
  EXPECT_GE(pieces, 1);
  for (size_t i = 0; i < heard.size(); i += 997)
    ASSERT_NEAR(heard[i], (i % 100) * 100 / 32768.0f, 1e-6f) << i;

  node.setVoice("nobody");
  const auto refused = node.synthesizer()->synthesize("Hello.", {});
  EXPECT_FALSE(refused.ok);
  EXPECT_EQ(refused.errorMessage, "HTTP 400: Invalid voice");
  settings.finalize();
  server.stop();
}

// The model nodes give the registered OpenAI provider, asked as they are set:
// the API with temperature and a reply's length, Codex by name only.
TEST(PhOpenAIModelNodes, GiveTheProviderAsTheyAreSet) {
  auto &engine = PhEngine::instance();
  if (!engine.findSubsystem<PhAiServer>())
    engine.registerSubsystem(std::make_unique<PhAiServer>());
  auto *server = engine.findSubsystem<PhAiServer>();
  PhTestProviders::server().add(std::make_shared<PhOpenAIProvider>());

  PhOpenAIModelNode node;
  node.setModel("gpt-test");
  std::string error;
  auto model = node.chatModel(error);
  ASSERT_TRUE(model) << error;
  EXPECT_EQ(model->name(), "openai");
  EXPECT_EQ(model->model(), "gpt-test");
  EXPECT_TRUE(model->supportsVision());
  auto *api = PhTypeRegistry::getType<PhOpenAIModelNode>();
  EXPECT_TRUE(api->findProperty("temperature"));
  EXPECT_FALSE(
      PhTypeRegistry::getType<PhCodexModelNode>()->findProperty("temperature"));

  PhOpenAIEmbeddingNode embedding;
  auto embedder = embedding.embedder(error);
  ASSERT_TRUE(embedder) << error;
  EXPECT_EQ(embedder->name(), "openai");

  // Codex is not registered here: its node says so rather than guessing.
  PhCodexModelNode codex;
  EXPECT_FALSE(codex.chatModel(error));
  EXPECT_NE(error.find("codex"), std::string::npos) << error;
  PhTestProviders::server().remove(PhAiProvider::kKind, "openai");
}

// Chat Completions, what a server "compatible with OpenAI" speaks: a tool's
// call goes back with its arguments as text, and its pictures after it.
TEST(PhOpenAIProtocol, AConversationIsChatCompletionsMessages) {
  PhAiRequest request;
  request.messages = {{PhAiRole::System, "Be brief."},
                      {PhAiRole::User, "Look."}};
  request.messages[1].images.push_back({"image/png", "AAAA"});
  PhAiMessage calls{PhAiRole::Assistant, ""};
  calls.toolCalls =
      Json::array({Json::object({{"id", "c1"},
                                 {"name", "zoom"},
                                 {"arguments", Json::object({{"x", 2}})}})});
  request.messages.push_back(calls);
  PhAiMessage answer{PhAiRole::Tool, "closer"};
  answer.toolCallId = "c1";
  answer.images.push_back({"image/jpeg", "BBBB"});
  request.messages.push_back(answer);
  request.schema = Json::object({{"type", "object"}});
  request.tools.push_back({"zoom", "Zooms in.", Json()});
  request.maxTokens = 100;

  const Json body = PhOpenAIProtocol::buildChatCompletion(request, "local");
  EXPECT_EQ(body["model"], "local");
  const Json &messages = body["messages"];
  ASSERT_EQ(messages.size(), 5u);
  EXPECT_EQ(messages[0]["content"], "Be brief.");
  EXPECT_EQ(messages[1]["content"][0]["image_url"]["url"],
            "data:image/png;base64,AAAA");
  EXPECT_EQ(messages[2]["tool_calls"][0]["function"]["arguments"], "{\"x\":2}");
  EXPECT_EQ(messages[3]["role"], "tool");
  EXPECT_EQ(messages[3]["tool_call_id"], "c1");
  EXPECT_EQ(messages[4]["role"], "user"); // the tool's picture
  EXPECT_EQ(body["response_format"]["json_schema"]["schema"]["type"], "object");
  EXPECT_EQ(body["tools"][0]["function"]["parameters"]["type"], "object");
  EXPECT_EQ(body["max_tokens"], 100);
  EXPECT_FALSE(body.has("temperature"));

  const auto reply = PhOpenAIProtocol::readChatCompletion(Json::fromJson(R"({
    "choices": [{"message": {"role": "assistant", "content": null,
      "tool_calls": [{"id": "c2", "type": "function",
        "function": {"name": "zoom", "arguments": "{\"x\": 3}"}}]},
      "finish_reason": "tool_calls"}],
    "usage": {"prompt_tokens": 9, "completion_tokens": 2}})"));
  ASSERT_TRUE(reply.ok) << reply.errorMessage;
  EXPECT_EQ(reply.message.toolCalls[0]["arguments"]["x"], 3);
  EXPECT_EQ(reply.promptTokens, 9);
  EXPECT_FALSE(PhOpenAIProtocol::readChatCompletion(Json::fromJson(R"({
    "choices": [{"message": {"role": "assistant", "tool_calls": [{"id": "c",
      "function": {"name": "zoom", "arguments": "{x"}}]}}]})"))
                   .ok);
}

// At another address the provider asks by Chat Completions, of the server's
// own first model, and sends nothing only OpenAI knows.
TEST(PhOpenAIProvider, AnotherServerIsAskedByChatCompletions) {
  PhHttpServer server;
  Json asked;
  std::string path;
  server.get("/v1/models",
             [](const PhHttpServer::Request &, PhHttpServer::Reply &reply) {
               reply.set(200, R"({"data": [{"id": "qwen3"}, {"id": "llama"}]})",
                         "application/json");
             });
  const auto answer = [&](const PhHttpServer::Request &request,
                          PhHttpServer::Reply &reply) {
    asked = Json::fromJson(request.body);
    path = request.path;
    if (path == "/v1/chat/completions")
      reply.set(200, R"({"choices": [{"message": {"role": "assistant",
        "content": "hi"}, "finish_reason": "stop"}]})",
                "application/json");
    else
      reply.set(200, R"({"status": "completed", "output": [{"type": "message",
        "content": [{"type": "output_text", "text": "hi"}]}]})",
                "application/json");
  };
  server.post("/v1/chat/completions", answer);
  server.post("/v1/responses", answer);
  ASSERT_TRUE(server.start(PhEndpoint(PhIpAddress::loopback(), 0)));

  PhSettingsServer settings;
  settings.initialize();
  settings.discoverSections();
  auto *openai = PhSettingsServer::section<PhOpenAISettings>();
  ASSERT_NE(openai, nullptr);
  openai->apiKey.clear();
  openai->model.clear();
  openai->baseUrl = "http://127.0.0.1:" + std::to_string(server.port());

  PhOpenAIProvider provider;
  PhAiRequest request;
  request.messages = {{PhAiRole::User, "hello"}};
  auto reply = provider.complete(request);
  ASSERT_TRUE(reply.ok) << reply.errorMessage;
  EXPECT_EQ(path, "/v1/chat/completions");
  EXPECT_EQ(asked["model"], "llama"); // the first, sorted
  EXPECT_EQ(reply.message.content, "hi");
  EXPECT_FALSE(asked.has("reasoning_effort"));

  // A thinking model told not to think, in each API's own words.
  openai->reasoningEffort = "none";
  reply = provider.complete(request);
  ASSERT_TRUE(reply.ok) << reply.errorMessage;
  EXPECT_EQ(asked["reasoning_effort"], "none");

  // Responses when asked for, still without OpenAI's encrypted reasoning.
  openai->api = PhOpenAIApiKind::Responses;
  reply = provider.complete(request);
  ASSERT_TRUE(reply.ok) << reply.errorMessage;
  EXPECT_EQ(path, "/v1/responses");
  EXPECT_FALSE(asked.has("include"));
  EXPECT_EQ(asked["reasoning"]["effort"], "none");
  openai->api = PhOpenAIApiKind::Auto;
  openai->reasoningEffort.clear();
  openai->baseUrl = "https://api.openai.com";
  server.stop();
}

// Against a real server of the same API (Ollama's /v1, LM Studio, vLLM):
// PH_OPENAI_COMPATIBLE_URL names it and PH_OPENAI_COMPATIBLE_MODEL a model
// it has; skipped without them.
TEST(PhOpenAIProvider, ACompatibleServerAnswersInShapeAndCallsTools) {
  const char *url = std::getenv("PH_OPENAI_COMPATIBLE_URL");
  const char *model = std::getenv("PH_OPENAI_COMPATIBLE_MODEL");
  if (!url || !model)
    GTEST_SKIP() << "set PH_OPENAI_COMPATIBLE_URL and _MODEL";
  PhSettingsServer settings;
  settings.initialize();
  settings.discoverSections();
  auto *openai = PhSettingsServer::section<PhOpenAISettings>();
  ASSERT_NE(openai, nullptr);
  openai->apiKey.clear();
  openai->baseUrl = url;
  openai->model = model;
  // A local thinking model otherwise thinks for most of a minute.
  openai->reasoningEffort = "none";

  PhOpenAIProvider provider;
  PhAiRequest request;
  request.temperature = 0.0f;
  request.messages = {{PhAiRole::User,
                       "Sort this message: the server is down and nobody can "
                       "log in. Is it urgent?"}};
  request.schema = Json::fromJson(R"({"type": "object", "properties": {
      "urgent": {"type": "boolean"}}, "required": ["urgent"]})");
  auto reply = provider.complete(request);
  ASSERT_TRUE(reply.ok) << reply.errorMessage;
  const Json shaped = Json::fromJson(reply.message.content);
  EXPECT_TRUE(shaped["urgent"].isBool()) << reply.message.content;

  request.schema = Json();
  request.messages = {
      {PhAiRole::User, "How many red chairs are in the warehouse?"}};
  request.tools.push_back(
      {"stock_count", "How many of an item are in the warehouse.",
       Json::fromJson(R"({"type": "object", "properties": {"item":
           {"type": "string"}}, "required": ["item"]})")});
  reply = provider.complete(request);
  ASSERT_TRUE(reply.ok) << reply.errorMessage;
  ASSERT_FALSE(reply.message.toolCalls.empty()) << reply.message.content;
  EXPECT_EQ(reply.message.toolCalls[0]["name"], "stock_count");
  openai->baseUrl = "https://api.openai.com";
  openai->model.clear();
  openai->reasoningEffort.clear();
}
