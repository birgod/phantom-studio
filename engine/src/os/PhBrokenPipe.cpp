#include "os/PhBrokenPipe.hpp"

#ifndef _WIN32
#include <csignal>
#include <mutex>
#endif

void phIgnoreBrokenPipes() {
#ifndef _WIN32
  static std::once_flag once;
  std::call_once(once, [] { std::signal(SIGPIPE, SIG_IGN); });
#endif
}
