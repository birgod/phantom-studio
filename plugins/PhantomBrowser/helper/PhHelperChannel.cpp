#include "PhHelperChannel.hpp"

#include <cstdio>
#include <mutex>
#include <thread>

#include "include/cef_parser.h"

#ifdef _WIN32
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#else
#include <cerrno>

#include <fcntl.h>
#include <unistd.h>
#endif

namespace {

#ifdef _WIN32
HANDLE commands = INVALID_HANDLE_VALUE;
HANDLE events = INVALID_HANDLE_VALUE;

int readSome(char *out, int size) {
  DWORD got = 0;
  return ReadFile(commands, out, static_cast<DWORD>(size), &got, nullptr)
             ? static_cast<int>(got)
             : 0;
}

bool writeSome(const char *data, size_t size, size_t &written) {
  DWORD put = 0;
  if (!WriteFile(events, data, static_cast<DWORD>(size), &put, nullptr))
    return false;
  written = put;
  return true;
}
#else
int commands = -1;
int events = -1;

int readSome(char *out, int size) {
  for (;;) {
    const ssize_t got = ::read(commands, out, static_cast<size_t>(size));
    if (got >= 0 || errno != EINTR)
      return static_cast<int>(got);
  }
}

bool writeSome(const char *data, size_t size, size_t &written) {
  for (;;) {
    const ssize_t put = ::write(events, data, size);
    if (put >= 0) {
      written = static_cast<size_t>(put);
      return true;
    }
    if (errno != EINTR)
      return false;
  }
}
#endif

} // namespace

void PhHelperChannel::claim() {
#ifdef _WIN32
  const HANDLE self = GetCurrentProcess();
  DuplicateHandle(self, GetStdHandle(STD_INPUT_HANDLE), self, &commands, 0,
                  FALSE, DUPLICATE_SAME_ACCESS);
  DuplicateHandle(self, GetStdHandle(STD_OUTPUT_HANDLE), self, &events, 0,
                  FALSE, DUPLICATE_SAME_ACCESS);
  for (const DWORD which :
       {STD_INPUT_HANDLE, STD_OUTPUT_HANDLE, STD_ERROR_HANDLE}) {
    const HANDLE inherited = GetStdHandle(which);
    SetStdHandle(which, nullptr);
    if (inherited && inherited != INVALID_HANDLE_VALUE)
      SetHandleInformation(inherited, HANDLE_FLAG_INHERIT, 0);
  }
#else
  commands = ::fcntl(STDIN_FILENO, F_DUPFD_CLOEXEC, 3);
  events = ::fcntl(STDOUT_FILENO, F_DUPFD_CLOEXEC, 3);
  if (const int nothing = ::open("/dev/null", O_RDWR); nothing >= 0) {
    ::dup2(nothing, STDIN_FILENO);
    ::dup2(nothing, STDOUT_FILENO);
    // What Chromium has to say is in its log file; to see it in a terminal
    // instead, for whoever works on this.
    if (!std::getenv("PH_BROWSER_STDERR"))
      ::dup2(nothing, STDERR_FILENO);
    if (nothing > STDERR_FILENO)
      ::close(nothing);
  }
#endif
}

void PhHelperChannel::send(CefRefPtr<CefDictionaryValue> event) {
  auto value = CefValue::Create();
  value->SetDictionary(event);
  std::string line = CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString();
  line += '\n';
  // Events come from several of the browser's threads.
  static std::mutex mutex;
  std::lock_guard lock(mutex);
  for (size_t sent = 0; sent < line.size();) {
    size_t written = 0;
    if (!writeSome(line.data() + sent, line.size() - sent, written))
      return; // gone; listen() notices
    sent += written;
  }
}

void PhHelperChannel::listen(
    std::function<void(CefRefPtr<CefDictionaryValue>)> command,
    std::function<void()> closed) {
  std::thread([command = std::move(command), closed = std::move(closed)] {
    std::string pending;
    char chunk[4096];
    for (int got; (got = readSome(chunk, sizeof chunk)) > 0;) {
      pending.append(chunk, static_cast<size_t>(got));
      size_t begin = 0;
      for (size_t end; (end = pending.find('\n', begin)) != std::string::npos;
           begin = end + 1) {
        auto value =
            CefParseJSON(pending.substr(begin, end - begin), JSON_PARSER_RFC);
        if (value && value->GetType() == VTYPE_DICTIONARY)
          command(value->GetDictionary());
      }
      pending.erase(0, begin);
    }
    closed();
  }).detach();
}
