#include "ai/PhAiProvider.hpp"

#include "ai/PhAgentBackend.hpp"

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
  }
  return false;
}

std::unique_ptr<PhAgentBackend>
PhAiProvider::createAgent(const PhAgentEnvironment &) {
  return nullptr;
}
