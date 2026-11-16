#include "input/PhGlobalInput.hpp"

#ifdef __linux__
std::unique_ptr<PhGlobalInput> phCreateEvdevGlobalInput(PhInputServer &server);
#endif

std::unique_ptr<PhGlobalInput> PhGlobalInput::create(PhInputServer &server) {
#ifdef __linux__
  return phCreateEvdevGlobalInput(server);
#else
  (void)server;
  return nullptr;
#endif
}
