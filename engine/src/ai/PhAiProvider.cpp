#include "PhAiProvider.hpp"
#include "PhApiAgent.hpp"
#include "PhMcpServer.hpp"
#include "PhVoiceDetector.hpp"

bool PhAiProvider::can(PhAiNeed need) const {
  switch (need) {
  case PhAiNeed::Chat:
    return supportsChat();
  case PhAiNeed::Tools:
    return supportsChat() && supportsTools();
  case PhAiNeed::Vision:
    return supportsChat() && supportsVision();
  case PhAiNeed::Embedding:
    return supportsEmbedding();
  case PhAiNeed::Transcription:
    return supportsTranscription();
  case PhAiNeed::VoiceActivity:
    return supportsVoiceActivity();
  case PhAiNeed::Speech:
    return supportsSpeech();
  }
  return false;
}

PhAiResponse PhAiProvider::transcribe(const PhAiTranscriptionRequest &) {
  PhAiResponse response;
  response.errorMessage = displayName() + " cannot transcribe speech";
  return response;
}

PhAiResponse PhAiProvider::synthesize(const PhAiSpeechRequest &,
                                      const SpeechCallback &) {
  PhAiResponse response;
  response.errorMessage = displayName() + " cannot speak";
  return response;
}

std::unique_ptr<PhVoiceDetector>
PhAiProvider::createVoiceDetector(const std::string &) const {
  return nullptr;
}

std::unique_ptr<PhAgentBackend>
PhAiProvider::createAgent(const PhAgentEnvironment &environment) {
  if (!environment.ai || !environment.mcp)
    return nullptr;
  auto agent =
      std::make_unique<PhApiAgent>(*environment.ai, environment.mcp->catalog());
  agent->setProvider(name());
  agent->setMaxIterations(environment.maxIterations);
  return agent;
}
