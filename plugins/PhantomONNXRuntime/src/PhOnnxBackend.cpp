#include "PhOnnxBackend.hpp"

#include "PhOnnxSession.hpp"

std::unique_ptr<PhMlSession>
PhOnnxBackend::createSession(const PhModelDesc &desc) {
  auto session = std::make_unique<PhOnnxSession>(desc);
  return session->isValid() ? std::move(session) : nullptr;
}

bool PhOnnxBackend::supportsDevice(PhMlDevice device) const {
  return PhOnnxSession::deviceAvailable(device);
}
