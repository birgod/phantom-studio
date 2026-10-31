// Stops the servos when the program driving them dies.
//
// A wheel in velocity mode keeps its last goal for as long as it has power, and
// a process that crashes, is killed, or loses its display says nothing on the
// way out. So the bus starts one of these beside it, which only waits for that
// process to be gone and then takes the port: wheels stopped, everything limp.
// When the bus closes normally it ends this first.
//
//   PhFeetechGuard <process id> <port> <baud> <id>...
//
// An id written w7 is a wheel. Built with the serial port's source rather than
// against the engine, so that it starts at once and from anywhere, and has
// nothing to go wrong but this.

#include "PhStsBus.hpp"
#include <charconv>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#else
#include <csignal>
#include <unistd.h>
#endif

namespace {

// A crashed process's port may take a moment to be free: Windows lets one
// handle have it, and closes the dead one's in its own time.
constexpr auto kOpenFor = std::chrono::seconds(3);

// Each round can be lost to what the dying process left half sent: a servo
// reading a broken packet takes the next bytes for the rest of it.
constexpr int kRounds = 3;

bool number(const std::string &text, unsigned long &value) {
  const char *end = text.data() + text.size();
  const auto [at, error] = std::from_chars(text.data(), end, value);
  return !text.empty() && error == std::errc() && at == end;
}

void waitForEndOf(unsigned long process) {
#if defined(_WIN32)
  HANDLE handle =
      OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(process));
  if (!handle)
    return; // gone already
  WaitForSingleObject(handle, INFINITE);
  CloseHandle(handle);
#else
  // It is the parent: when it goes, this is handed to another.
  while (static_cast<unsigned long>(getppid()) == process)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
#endif
}

} // namespace

int main(int argc, char **argv) {
  std::vector<std::string> args(argv + 1, argv + argc);
  unsigned long process = 0, baud = 0;
  if (args.size() < 4 || !number(args[0], process) || !number(args[2], baud))
    return 2;
  std::vector<uint8_t> wheels, all;
  for (size_t i = 3; i < args.size(); ++i) {
    const bool wheel = args[i][0] == 'w';
    unsigned long id = 0;
    if (!number(args[i].substr(wheel ? 1 : 0), id) ||
        id >= static_cast<unsigned long>(kPhStsBroadcast))
      return 2;
    all.push_back(static_cast<uint8_t>(id));
    if (wheel)
      wheels.push_back(static_cast<uint8_t>(id));
  }

#if !defined(_WIN32)
  // What ends the program ends this too when they share a terminal or a
  // session, just when it is needed. The bus ends it with SIGKILL.
  for (const int ignored : {SIGHUP, SIGINT, SIGQUIT, SIGTERM, SIGPIPE})
    std::signal(ignored, SIG_IGN);
#endif

  waitForEndOf(process);

  PhStsSerialTransport transport;
  const auto end = std::chrono::steady_clock::now() + kOpenFor;
  while (!transport.open(args[1], static_cast<int>(baud))) {
    if (std::chrono::steady_clock::now() >= end)
      return 1; // unplugged: nothing can be told anything
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  PhStsBus bus(transport);
  for (int round = 0; round < kRounds; ++round) {
    bus.stopAndLimp(wheels, all);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  return 0;
}
