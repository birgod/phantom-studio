#include "PhLightGbmBackend.hpp"
#include "PhLightGbmSession.hpp"

std::unique_ptr<PhMlSession>
PhLightGbmBackend::createSession(const PhModelDesc &desc) {
  auto session = std::make_unique<PhLightGbmSession>(desc);
  return session->isValid() ? std::move(session) : nullptr;
}
