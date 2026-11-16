#include "network/PhTcpStream.hpp"

#include "network/PhNetworkServer.hpp"
#include "network/PhSocketPoller.hpp"
#include "network/PhTcpSocket.hpp"

#include <mutex>

struct PhTcpStream::Impl {
  std::mutex mutex;
  PhNetworkServer *server = nullptr;
  std::unique_ptr<PhTcpSocket> socket;
  std::string buffer;
  LineCallback onLine;
};

PhTcpStream::PhTcpStream() : _impl(std::make_unique<Impl>()) {}
PhTcpStream::~PhTcpStream() { stop(); }

void PhTcpStream::start(PhNetworkServer *server,
                        std::unique_ptr<PhTcpSocket> socket,
                        LineCallback onLine) {
  stop();
  if (!server || !socket) {
    return;
  }
  PhSocket::Handle handle;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->server = server;
    socket->setBlocking(false);
    _impl->socket = std::move(socket);
    _impl->onLine = std::move(onLine);
    _impl->buffer.clear();
    handle = _impl->socket->handle();
  }
  server->watch(handle, PhSocketPoller::Read,
                [this](uint32_t) { onReadable(); });
}

void PhTcpStream::onReadable() {
  PhNetworkServer *closedServer = nullptr;
  PhSocket::Handle closedHandle = PhSocket::InvalidHandle;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (!_impl->socket) {
      return;
    }
    char buf[65536];
    long n;
    bool peerClosed = false;
    while ((n = _impl->socket->receive(buf, sizeof(buf))) != 0) {
      if (n < 0) {
        break; // WouldBlock (drained) or error
      }
      _impl->buffer.append(buf, static_cast<size_t>(n));
    }
    if (n == 0) {
      peerClosed = true;
    }

    size_t pos;
    while ((pos = _impl->buffer.find('\n')) != std::string::npos) {
      std::string line = _impl->buffer.substr(0, pos);
      _impl->buffer.erase(0, pos + 1);
      if (!line.empty() && line.back() == '\r') {
        line.pop_back();
      }
      if (_impl->onLine) {
        _impl->onLine(line);
      }
    }

    if (peerClosed) {
      closedServer = _impl->server;
      closedHandle = _impl->socket->handle();
      _impl->socket.reset();
    }
  }
  // Stop watching a closed socket (a closed fd polls readable forever).
  if (closedServer && closedHandle != PhSocket::InvalidHandle) {
    closedServer->unwatch(closedHandle);
  }
}

void PhTcpStream::stop() {
  PhNetworkServer *server = nullptr;
  PhSocket::Handle handle = PhSocket::InvalidHandle;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    server = _impl->server;
    if (_impl->socket) {
      handle = _impl->socket->handle();
    }
  }
  if (server && handle != PhSocket::InvalidHandle) {
    server->unwatch(handle);
  }
  std::lock_guard<std::mutex> lock(_impl->mutex);
  _impl->socket.reset();
  _impl->server = nullptr;
  _impl->onLine = nullptr;
  _impl->buffer.clear();
}

bool PhTcpStream::isOpen() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->socket != nullptr;
}

bool PhTcpStream::sendLine(const std::string &line) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  if (!_impl->socket) {
    return false;
  }
  std::string framed = line;
  framed.push_back('\n');
  return _impl->socket->sendAll(framed.data(), framed.size());
}
