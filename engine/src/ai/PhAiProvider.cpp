#include "ai/PhAiProvider.hpp"

#include "ai/PhAgentBackend.hpp"
#include "network/PhHttpClient.hpp"

#include <utility>

void phAiHttpDefaults(PhHttpClient &client, std::stop_token stop) {
  PhHttpClient::RetryPolicy retry;
  retry.retries = 2;
  // A generation asked again changes nothing; what was refused as busy is
  // not billed.
  retry.unsafeToo = true;
  client.setRetryPolicy(retry);
  if (stop.stop_possible())
    client.setStopToken(std::move(stop));
}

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
