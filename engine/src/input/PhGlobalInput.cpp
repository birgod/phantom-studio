#include "input/PhGlobalInput.hpp"

#if defined(__linux__)
std::unique_ptr<PhGlobalInput> phCreateEvdevGlobalInput(PhInputServer &server);
#elif defined(_WIN32)
std::unique_ptr<PhGlobalInput>
phCreateRawInputGlobalInput(PhInputServer &server);
#endif

std::unique_ptr<PhGlobalInput> PhGlobalInput::create(PhInputServer &server) {
#if defined(__linux__)
  return phCreateEvdevGlobalInput(server);
#elif defined(_WIN32)
  return phCreateRawInputGlobalInput(server);
#else
  (void)server;
  return nullptr;
#endif
}
