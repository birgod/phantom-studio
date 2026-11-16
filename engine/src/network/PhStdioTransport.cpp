#include "network/PhStdioTransport.hpp"

#include "reflection/PhApi.hpp"

#include <mutex>

#ifdef PH_PLATFORM_WINDOWS
#include <io.h>
#define ph_read _read
#define ph_write _write
#else
#include <unistd.h>
#define ph_read ::read
#define ph_write ::write
#endif

struct PhStdioTransport::Impl {
  int readFd;
  int writeFd;
  std::string inbuf;
  std::mutex writeMutex;
  bool closed = false;
};

PhStdioTransport::PhStdioTransport() : PhStdioTransport(0, 1) {}

PhStdioTransport::PhStdioTransport(int readFd, int writeFd)
    : _impl(std::make_unique<Impl>()) {
  _impl->readFd = readFd;
  _impl->writeFd = writeFd;
}

PhStdioTransport::~PhStdioTransport() = default;

bool PhStdioTransport::send(const std::string &message) {
  std::lock_guard<std::mutex> lock(_impl->writeMutex);
  if (_impl->closed) {
    return false;
  }
  std::string framed = message;
  framed.push_back('\n');
  size_t sent = 0;
  while (sent < framed.size()) {
    const auto n = ph_write(_impl->writeFd, framed.data() + sent,
                            static_cast<unsigned>(framed.size() - sent));
    if (n <= 0) {
      return false;
    }
    sent += static_cast<size_t>(n);
  }
  return true;
}

bool PhStdioTransport::receive(std::string &message) {
  for (;;) {
    const auto nl = _impl->inbuf.find('\n');
    if (nl != std::string::npos) {
      message = _impl->inbuf.substr(0, nl);
      _impl->inbuf.erase(0, nl + 1);
      if (!message.empty() && message.back() == '\r') {
        message.pop_back();
      }
      return true;
    }
    char buf[4096];
    const auto n = ph_read(_impl->readFd, buf, sizeof(buf));
    if (n <= 0) {
      return false;
    }
    _impl->inbuf.append(buf, static_cast<size_t>(n));
  }
}

void PhStdioTransport::close() { _impl->closed = true; }
