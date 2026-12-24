#include "input/PhGlobalInput.hpp"

#if defined(__linux__)
std::unique_ptr<PhGlobalInput> phCreateEvdevGlobalInput(PhInputServer &server);
#elif defined(_WIN32)
std::unique_ptr<PhGlobalInput>
phCreateRawInputGlobalInput(PhInputServer &server);
#elif defined(__APPLE__)
std::unique_ptr<PhGlobalInput>
phCreateEventTapGlobalInput(PhInputServer &server);
#endif

std::unique_ptr<PhGlobalInput> PhGlobalInput::create(PhInputServer &server) {
#if defined(__linux__)
  return phCreateEvdevGlobalInput(server);
#elif defined(_WIN32)
  return phCreateRawInputGlobalInput(server);
#elif defined(__APPLE__)
  return phCreateEventTapGlobalInput(server);
#else
  (void)server;
  return nullptr;
#endif
}
