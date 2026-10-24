#include "PhOpenAIProtocol.hpp"
#include "PhOpenAIProvider.hpp"
#include <PhAiServer.hpp>
#include <PhApiAgent.hpp>
#include <PhToolCatalog.hpp>
#include <PhWav.hpp>
#include <gtest/gtest.h>
#include <memory>

namespace {
using Json = nlohmann::json;

Json textItem(const std::string &text) {
  return {{"type", "message"},
          {"id", "msg_1"},
          {"role", "assistant"},
          {"status", "completed"},
          {"content", Json::array({{{"type", "output_text"},
                                    {"text", text},
                                    {"annotations", Json::array()}}})}};
}

Json reasoningItem() {
  return {{"type", "reasoning"},
          {"id", "rs_1"},
          {"summary", Json::array()},
          {"encrypted_content", "opaque"}};
}

Json functionItem() {
  return {{"type", "function_call"},
          {"id", "fc_1"},
          {"call_id", "call_1"},
          {"name", "render"},
          {"arguments", R"({"width":640})"},
          {"status", "completed"}};
}

Json completed(Json output) {
  return {{"status", "completed"},
          {"error", nullptr},
          {"output", std::move(output)},
          {"usage", {{"input_tokens", 42}, {"output_tokens", 17}}}};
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
  EXPECT_EQ(content[0],
            (Json{{"type", "input_file"},
                  {"filename", "diagram.pdf"},
                  {"file_data", "data:application/pdf;base64,cGRm"}}));
  EXPECT_EQ(content[1], (Json{{"type", "input_image"},
                              {"image_url", "data:image/png;base64,cG5n"}}));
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
  EXPECT_FALSE(body.contains("temperature"));
  EXPECT_FALSE(body.contains("max_output_tokens"));
  EXPECT_EQ(body["store"], false);
  EXPECT_EQ(body["include"], Json::array({"reasoning.encrypted_content"}));

  request.model = "requested-model";
  request.temperature = 0.5f;
  request.maxTokens = 4096;
  request.tools.push_back({"render", "Render a scene", {{"type", "object"}}});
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
      output.push_back(functionItem());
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
                (Json{{"width", 640}}));
    }
    PhAiRequest next;
    next.messages.push_back(phAiMessageFromJson(
        Json::parse(phAiMessageToJson(response.message).dump())));
    EXPECT_EQ(PhOpenAIProtocol::buildRequest(next, "test-model")["input"],
              output);
  }
}

TEST(PhOpenAIProtocol, BuildsProviderNeutralAssistantToolCalls) {
  PhAiMessage assistant{PhAiRole::Assistant, "Rendering"};
  assistant.toolCalls = Json::array({{{"id", "call_1"},
                                      {"name", "render"},
                                      {"arguments", {{"width", 640}}}}});
  PhAiRequest request;
  request.messages.push_back(assistant);
  const auto input =
      PhOpenAIProtocol::buildRequest(request, "test-model")["input"];
  ASSERT_EQ(input.size(), 2u);
  EXPECT_EQ(input[0]["content"], "Rendering");
  EXPECT_EQ(input[1]["type"], "function_call");
  EXPECT_EQ(Json::parse(input[1]["arguments"].get<std::string>()),
            (Json{{"width", 640}}));
}

TEST(PhOpenAIProtocol, RejectsIncompleteAndFailedResponsesBeforeExposingCalls) {
  for (const auto &status :
       {"incomplete", "failed", "cancelled", "in_progress", "queued"}) {
    auto json = completed(Json::array({functionItem()}));
    json["status"] = status;
    json["incomplete_details"] = {{"reason", "max_output_tokens"}};
    const auto response = PhOpenAIProtocol::readResponse(json);
    EXPECT_FALSE(response.ok);
    EXPECT_TRUE(response.message.toolCalls.empty());
    EXPECT_NE(response.errorMessage.find(status), std::string::npos);
  }
  const auto response = PhOpenAIProtocol::readResponse(
      {{"status", "failed"}, {"error", {{"message", "server error"}}}});
  EXPECT_FALSE(response.ok);
  EXPECT_NE(response.errorMessage.find("server error"), std::string::npos);
}

TEST(PhOpenAIProtocol, ReportsRefusalAndMalformedResponses) {
  auto refusal = textItem("");
  refusal["content"] =
      Json::array({{{"type", "refusal"}, {"refusal", "Cannot assist"}}});
  const auto response =
      PhOpenAIProtocol::readResponse(completed(Json::array({refusal})));
  EXPECT_FALSE(response.ok);
  EXPECT_NE(response.errorMessage.find("Cannot assist"), std::string::npos);
  for (const auto &json : {Json(), Json::array(), Json{{"status", "completed"}},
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
  PhAiServer server;
  PhToolCatalog catalog;
  auto provider = std::make_shared<ScriptedOpenAIProvider>();
  const Json firstOutput =
      Json::array({reasoningItem(), textItem("Rendering"), functionItem()});
  provider->responses = {completed(firstOutput),
                         completed(Json::array({textItem("Done")})),
                         completed(Json::array({textItem("Continued")}))};
  server.registerProvider(provider);
  catalog.add({"render",
               "Render a scene",
               {{"type", "object"}},
               [](const Json &args) {
                 EXPECT_EQ(args["width"], 640);
                 return Json{
                     {"content",
                      Json::array({{{"type", "text"}, {"text", "Scene view"}},
                                   {{"type", "image"},
                                    {"mimeType", "image/png"},
                                    {"data", "cG5n"}}})}};
               },
               true});
  PhApiAgent agent(server, catalog);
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

  PhApiAgent resumed(server, catalog);
  resumed.restoreState(Json::parse(agent.saveState().dump()));
  resumed.runTurn("Continue", checkEvent);
  ASSERT_EQ(provider->requests.size(), 3u);
  const auto &restored = provider->requests[2]["input"];
  for (size_t i = 0; i < secondInput.size(); ++i)
    EXPECT_EQ(restored[i], secondInput[i]);
}

// The recording goes up as a file in a form, its bytes as they are.
TEST(PhOpenAIProtocol, SendsSpeechAsAFormWithTheRecordingInIt) {
  PhAiTranscriptionRequest request;
  request.samples = {0.0f, 0.5f};
  request.sampleRate = 16000;
  request.language = "ja";
  request.prompt = "Phantom Studio";
  const auto form = PhOpenAIProtocol::buildTranscription(
      request, "gpt-4o-mini-transcribe", "XYZ");
  ASSERT_TRUE(form);
  EXPECT_EQ(form->contentType, "multipart/form-data; boundary=XYZ");
  const auto has = [&](const std::string &part) {
    return form->body.find(part) != std::string::npos;
  };
  EXPECT_TRUE(has("name=\"model\"\r\n\r\ngpt-4o-mini-transcribe\r\n"));
  EXPECT_TRUE(has("name=\"language\"\r\n\r\nja\r\n"));
  EXPECT_TRUE(has("name=\"prompt\"\r\n\r\nPhantom Studio\r\n"));
  // The recording goes up as a WAV file, its bytes as they are.
  const std::string wav = phEncodeWav(request.samples.data(), 2, 1, 16000);
  EXPECT_TRUE(has("filename=\"speech.wav\"\r\nContent-Type: audio/wav\r\n\r\n" +
                  wav + "\r\n--XYZ--\r\n"));

  request.samples.clear();
  EXPECT_FALSE(PhOpenAIProtocol::buildTranscription(request, "m", "XYZ"));

  const PhAiResponse heard =
      PhOpenAIProtocol::readTranscription({{"text", "konnichiwa"}});
  ASSERT_TRUE(heard.ok);
  EXPECT_EQ(heard.message.content, "konnichiwa");
  EXPECT_FALSE(PhOpenAIProtocol::readTranscription({{"error", "x"}}).ok);
}
