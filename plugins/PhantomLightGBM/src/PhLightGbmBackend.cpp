#include "PhLightGbmBackend.hpp"

#include "PhLightGbmSession.hpp"
#include "PhLightGbmTrainer.hpp"

std::unique_ptr<PhMlSession>
PhLightGbmBackend::createSession(const PhModelDesc &desc) {
  auto session = std::make_unique<PhLightGbmSession>(desc);
  return session->isValid() ? std::move(session) : nullptr;
}

std::unique_ptr<PhMlTrainer> PhLightGbmBackend::createTrainer() {
  return std::make_unique<PhLightGbmTrainer>();
}
