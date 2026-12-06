#include "PhGeminiProtocol.hpp"

#include <codec/PhCodecs.hpp>
#include <core/PhBase64.hpp>
#include "PhGeminiProvider.hpp"
#include "PhGeminiSpeechNodes.hpp"

#include <cstdint>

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

Json toolResponse() {
  return Json::object(
      {{"status", "requires_action"},
       {"steps", Json::array({Json::object({{"type", "thought"},
                                            {"signature", "opaque-signature"}}),
                              Json::object({{"type", "function_call"},
                                            {"id", "call1"},
                                            {"name", "inspect"},
                                            {"arguments",
                                             Json::object({{"value", 3}})}})})},
       {"usage", Json::object({{"total_input_tokens", 120},
                               {"total_output_tokens", 40},
                               {"total_thought_tokens", 5}})}});
}
} // namespace

TEST(PhGeminiProtocol, ReplaysSignedStepsAndKeepsNextUserTurn) {
  const auto reply = PhGeminiProtocol::readResponse(toolResponse());
  ASSERT_TRUE(reply.ok) << reply.errorMessage;
  EXPECT_EQ(reply.promptTokens, 120);
  EXPECT_EQ(reply.completionTokens, 45);
  EXPECT_EQ(reply.message.providerContent, toolResponse()["steps"]);
  PhAiRequest request;
  request.messages.push_back({PhAiRole::System, "Use tools"});
  request.messages.push_back({PhAiRole::User, "Inspect"});
  request.messages.push_back(
      phAiMessageFromJson(phAiMessageToJson(reply.message)));
  PhAiMessage result{PhAiRole::Tool, "value=3"};
  result.toolCallId = "call1";
  result.images.push_back({"image/png", "encoded-image"});
  request.messages.push_back(result);
  request.messages.push_back({PhAiRole::Assistant, "Done"});
  request.messages.push_back({PhAiRole::User, "Now change it"});
  const auto body = PhGeminiProtocol::buildRequest(request, "configured-model");
  EXPECT_EQ(body["model"], "configured-model");
  EXPECT_EQ(body["store"], false);
  EXPECT_FALSE(body.has("previous_interaction_id"));
  EXPECT_EQ(body["system_instruction"], "Use tools");
  const auto &input = body["input"];
  ASSERT_EQ(input.size(), 6);
  EXPECT_EQ(input[1], toolResponse()["steps"][0]);
  EXPECT_EQ(input[2], toolResponse()["steps"][1]);
  EXPECT_EQ(input[3]["call_id"], "call1");
  EXPECT_EQ(input[3]["name"], "inspect");
  EXPECT_EQ(input[3]["result"][1]["type"], "image");
  EXPECT_EQ(input[4]["type"], "model_output");
  EXPECT_EQ(input[5]["type"], "user_input");
  EXPECT_EQ(input[5]["content"][0]["text"], "Now change it");
}

TEST(PhGeminiProtocol, PreservesTextOnlyResponseSteps) {
  Json response = Json::object(
      {{"status", "completed"},
       {"steps",
        Json::array(
            {Json::object({{"type", "thought"}, {"signature", "signed"}}),
             Json::object({{"type", "model_output"},
                           {"content", Json::array({Json::object(
                                           {{"type", "text"},
                                            {"text", "answer"}})})}})})}});
  const auto reply = PhGeminiProtocol::readResponse(response);
  ASSERT_TRUE(reply.ok);
  EXPECT_EQ(reply.message.content, "answer");
  PhAiRequest request;
  request.messages = {reply.message, {PhAiRole::User, "follow up"}};
  const auto input = PhGeminiProtocol::buildRequest(request, "model")["input"];
  EXPECT_EQ(input[0], response["steps"][0]);
  EXPECT_EQ(input[1], response["steps"][1]);
  EXPECT_EQ(input.size(), 3);
}

TEST(PhGeminiProtocol, SendsImagesDocumentsAndExplicitGenerationSettings) {
  PhAiRequest request;
  request.model = "chosen-model";
  request.maxTokens = 2048;
  request.temperature = 0.5f;
  PhAiMessage message{PhAiRole::User, "read these"};
  message.images.push_back({"image/jpeg", "image-data"});
  message.documents.push_back({"application/pdf", "pdf-data", "plan.pdf"});
  request.messages.push_back(message);
  request.tools.push_back(
      {"inspect", "Inspect an object", Json::object({{"type", "object"}})});
  auto body = PhGeminiProtocol::buildRequest(request, "default-model");
  EXPECT_EQ(body["model"], "chosen-model");
  EXPECT_EQ(body["input"][0]["content"][1]["data"], "image-data");
  EXPECT_EQ(body["input"][0]["content"][2]["type"], "document");
  EXPECT_EQ(body["input"][0]["content"][2]["mime_type"], "application/pdf");
  EXPECT_EQ(body["generation_config"]["max_output_tokens"], 2048);
  EXPECT_EQ(body["generation_config"]["temperature"], 0.5f);
  EXPECT_EQ(body["tools"][0]["name"], "inspect");
  request.maxTokens = 0;
  request.temperature = 1.0f;
  EXPECT_FALSE(PhGeminiProtocol::buildRequest(request, "default")
                   .has("generation_config"));
  EXPECT_TRUE(PhGeminiProvider().supportsDocuments());
  EXPECT_FALSE(PhAntigravityProvider().supportsVision());
}

TEST(PhGeminiProtocol, PairsParallelToolResultsByCallId) {
  auto response = toolResponse();
  response["steps"].push(Json::object({{"type", "function_call"},
                                       {"id", "call2"},
                                       {"name", "second"},
                                       {"arguments", Json::object()}}));
  const auto reply = PhGeminiProtocol::readResponse(response);
  ASSERT_TRUE(reply.ok);
  PhAiMessage first{PhAiRole::Tool, "one"}, second{PhAiRole::Tool, "two"};
  first.toolCallId = "call1";
  second.toolCallId = "call2";
  PhAiRequest request;
  request.messages = {reply.message, second, first};
  const auto input = PhGeminiProtocol::buildRequest(request, "m")["input"];
  EXPECT_EQ(input[3]["name"], "second");
  EXPECT_EQ(input[4]["name"], "inspect");
}

TEST(PhGeminiProtocol, RejectsFailedEmptyAndMalformedResponses) {
  for (const Json &response : std::vector<Json>{
           nullptr, Json::array(), Json::object({{"status", "failed"}}),
           Json::object({{"status", "cancelled"}}),
           Json::object({{"status", "in_progress"}}),
           Json::object(
               {{"error", Json::object({{"message", "quota exceeded"}})}}),
           Json::object({{"status", "completed"}, {"steps", Json::array()}}),
           Json::object({{"status", "completed"}, {"steps", "invalid"}})}) {
    const auto reply = PhGeminiProtocol::readResponse(response);
    EXPECT_FALSE(reply.ok) << response.toJson();
    EXPECT_FALSE(reply.errorMessage.empty());
  }
  auto response = toolResponse();
  response["steps"][1]["arguments"] = "invalid";
  EXPECT_FALSE(PhGeminiProtocol::readResponse(response).ok);
  response = toolResponse();
  response["steps"][1]["id"] = "";
  EXPECT_FALSE(PhGeminiProtocol::readResponse(response).ok);
}

TEST(PhGeminiProtocol, ParsesModelIdsAndIgnoresCliDiagnostics) {
  EXPECT_EQ(PhGeminiProtocol::modelSlug(
                "gemini-3.8-flash-medium\tGemini 3.8 Flash (Medium)"),
            "gemini-3.8-flash-medium");
  EXPECT_EQ(PhGeminiProtocol::modelSlug("  claude-sonnet-4-6    Claude Sonnet"),
            "claude-sonnet-4-6");
  EXPECT_TRUE(
      PhGeminiProtocol::modelSlug("Fetching available models...").empty());
  EXPECT_TRUE(PhGeminiProtocol::modelSlug("Error: network-error").empty());
  EXPECT_TRUE(PhGeminiProtocol::modelSlug("  ").empty());
}

// Gemini listens through generateContent: the recording inline with the
// instruction, and the transcript is the reply's text.
TEST(PhGeminiProtocol, TranscribesThroughGenerateContent) {
  const std::vector<float> samples = {0.0f, 0.5f};
  PhGeminiProtocol::Transcription request;
  request.language = "ja";
  const auto [path, body] =
      PhGeminiProtocol::buildTranscription(samples, 16000, request, "gemini-x");
  EXPECT_EQ(path, "/v1beta/models/gemini-x:generateContent");
  const auto &parts = body["contents"][0]["parts"];
  ASSERT_EQ(parts.size(), 2u);
  EXPECT_NE(parts[0]["text"].asString().find("It is in ja."),
            std::string::npos);
  EXPECT_EQ(parts[1]["inline_data"]["mime_type"], "audio/wav");
  // A WAV: "RIFF" is "UklGR" in Base64.
  EXPECT_EQ(parts[1]["inline_data"]["data"].asString().rfind("UklGR", 0), 0u);

  const Json reply = Json::object(
      {{"candidates",
        Json::array({Json::object(
            {{"content",
              Json::object(
                  {{"parts",
                    Json::array({Json::object({{"text", "konni"}}),
                                 Json::object({{"text", "chiwa"}})})}})}})})}});
  const PhAiResponse heard = PhGeminiProtocol::readTranscription(reply);
  ASSERT_TRUE(heard.ok);
  EXPECT_EQ(heard.message.content, "konnichiwa");
  EXPECT_FALSE(PhGeminiProtocol::readTranscription(Json::object()).ok);
}

// Text to speech through the Interactions API: the voice in the speech
// config, how to say it as a style rather than in what is read.
TEST(PhGeminiProtocolTest, AsksForSpeechInAVoice) {
  PhGeminiProtocol::Speech request;
  request.text = "Have a wonderful day!";
  Json body = PhGeminiProtocol::buildSpeech(request);
  EXPECT_EQ(body["model"], "gemini-3.8-flash-tts");
  EXPECT_EQ(body["response_format"]["type"], "audio");
  EXPECT_EQ(body["generation_config"]["speech_config"][0]["voice"], "Kore");
  const auto &text = body["input"][0]["content"][0];
  EXPECT_EQ(text["text"], "Have a wonderful day!");
  EXPECT_FALSE(text.has("annotations"));

  request.voice = "Puck";
  request.instructions = "cheerful and friendly";
  body = PhGeminiProtocol::buildSpeech(request);
  EXPECT_EQ(body["generation_config"]["speech_config"][0]["voice"], "Puck");
  const auto &style = body["input"][0]["content"][0]["annotations"][0];
  EXPECT_EQ(style["type"], "speech_metadata");
  EXPECT_EQ(style["style"], "cheerful and friendly");
  EXPECT_EQ(PhGeminiProtocol::speechVoices().size(), 30u);
}

// The nodes offer what the service has, the default first.
TEST(PhGeminiSpeechNodes, OfferTheModelsAndVoices) {
  PhGeminiVoiceNode voice;
  EXPECT_EQ(voice.voiceChoices().rfind("\tDefault (Kore)", 0), 0u);
  EXPECT_NE(voice.modelChoices().find("\ngemini-3.8-flash-tts"),
            std::string::npos);
  voice.setVoice("Puck");
  EXPECT_NE(voice.synthesizer(), nullptr);
  PhGeminiTranscriberNode ears;
  ears.setLanguage("ja");
  EXPECT_NE(ears.modelChoices().find("\tDefault (gemini-"), std::string::npos);
  EXPECT_NE(ears.transcriber(), nullptr);
}

namespace {
Json speechReply(const std::string &bytes, const std::string &mime = {}) {
  Json audio = Json::object(
      {{"type", "audio"},
       {"data", phBase64Encode(reinterpret_cast<const uint8_t *>(bytes.data()),
                               bytes.size())}});
  if (!mime.empty())
    audio["mime_type"] = mime;
  return Json::object(
      {{"steps",
        Json::array({Json::object({{"type", "user_input"}}),
                     Json::object({{"type", "model_output"},
                                   {"content", Json::array({audio})}})})}});
}
} // namespace

// A unary answer is a WAV; raw 16-bit PCM is read at the rate its type says.
TEST(PhGeminiProtocolTest, ReadsTheAudioOfTheAnswer) {
  const std::vector<float> stereo = {0.5f, 0.25f, 0.5f, 0.25f};
  std::vector<float> samples;
  int rate = 0;
  std::string error;
  ASSERT_TRUE(PhGeminiProtocol::readSpeech(
      speechReply(wavBytes(stereo.data(), 2, 2, 24000)), samples, rate, error))
      << error;
  EXPECT_EQ(rate, 24000);
  ASSERT_EQ(samples.size(), 2u);
  EXPECT_NEAR(samples[0], 0.375f, 1e-3f);

  const int16_t raw[] = {16384, -16384};
  ASSERT_TRUE(PhGeminiProtocol::readSpeech(
      speechReply(std::string(reinterpret_cast<const char *>(raw), 4),
                  "audio/l16;rate=16000"),
      samples, rate, error));
  EXPECT_EQ(rate, 16000);
  ASSERT_EQ(samples.size(), 2u);
  EXPECT_FLOAT_EQ(samples[1], -0.5f);

  EXPECT_FALSE(
      PhGeminiProtocol::readSpeech(Json::object(), samples, rate, error));
  EXPECT_EQ(error, "the response carries no audio");
}
