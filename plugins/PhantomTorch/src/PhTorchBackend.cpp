#include "PhTorchBackend.hpp"

#include "PhTorchSession.hpp"

std::unique_ptr<PhMlSession>
PhTorchBackend::createSession(const PhModelDesc &desc) {
  auto session = std::make_unique<PhTorchSession>(desc);
  return session->isValid() ? std::move(session) : nullptr;
}

bool PhTorchBackend::supportsDevice(PhMlDevice device) const {
  return PhTorchSession::deviceAvailable(device);
}
