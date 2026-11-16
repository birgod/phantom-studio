#include "PhZmq.hpp"

#include <set>

#include <zmq.h>

namespace {

// The module's one context, and every socket made in it.
std::mutex gMutex;
void *gContext = nullptr;
std::set<PhZmqSocket *> gSockets;

// Called with gMutex held.
void *contextLocked() {
  if (!gContext) {
    gContext = zmq_ctx_new();
    if (gContext)
      zmq_ctx_set(gContext, ZMQ_IO_THREADS, 1);
  }
  return gContext;
}

std::string lastError() { return zmq_strerror(zmq_errno()); }

int typeOf(PhZmqPattern pattern) {
  switch (pattern) {
  case PhZmqPattern::Publish:
    return ZMQ_PUB;
  case PhZmqPattern::Subscribe:
    return ZMQ_SUB;
  case PhZmqPattern::Push:
    return ZMQ_PUSH;
  case PhZmqPattern::Pull:
    return ZMQ_PULL;
  case PhZmqPattern::Request:
    return ZMQ_REQ;
  case PhZmqPattern::Reply:
    return ZMQ_REP;
  }
  return ZMQ_PUB;
}

} // namespace

PhZmqSocket::PhZmqSocket() {
  std::lock_guard lock(gMutex);
  gSockets.insert(this);
}

PhZmqSocket::~PhZmqSocket() {
  {
    std::lock_guard lock(gMutex);
    gSockets.erase(this);
  }
  close();
}

bool PhZmqSocket::open(PhZmqPattern pattern, const std::string &endpoint,
                       bool bind, std::string &error) {
  void *context;
  {
    std::lock_guard lock(gMutex);
    context = contextLocked();
  }
  std::lock_guard lock(_mutex);
  if (_socket) {
    zmq_close(_socket);
    _socket = nullptr;
  }
  if (!context) {
    error = "No ZeroMQ context";
    return false;
  }
  void *socket = zmq_socket(context, typeOf(pattern));
  if (!socket) {
    error = lastError();
    return false;
  }
  // Nothing waits to be sent when it closes: a node that stops stops.
  const int linger = 0;
  zmq_setsockopt(socket, ZMQ_LINGER, &linger, sizeof linger);
  if (pattern == PhZmqPattern::Request) {
    // A request with no reply does not stop the next one going.
    const int relaxed = 1;
    zmq_setsockopt(socket, ZMQ_REQ_RELAXED, &relaxed, sizeof relaxed);
    zmq_setsockopt(socket, ZMQ_REQ_CORRELATE, &relaxed, sizeof relaxed);
  }
  const int result = bind ? zmq_bind(socket, endpoint.c_str())
                          : zmq_connect(socket, endpoint.c_str());
  if (result != 0) {
    error = (bind ? "Cannot bind " : "Cannot connect to ") + endpoint + ": " +
            lastError();
    zmq_close(socket);
    return false;
  }
  _socket = socket;
  return true;
}

void PhZmqSocket::close() {
  std::lock_guard lock(_mutex);
  if (_socket) {
    zmq_close(_socket);
    _socket = nullptr;
  }
}

bool PhZmqSocket::isOpen() const {
  std::lock_guard lock(_mutex);
  return _socket != nullptr;
}

bool PhZmqSocket::subscribe(const std::string &prefix, std::string &error) {
  std::lock_guard lock(_mutex);
  if (!_socket) {
    error = "Not open";
    return false;
  }
  if (zmq_setsockopt(_socket, ZMQ_SUBSCRIBE, prefix.data(), prefix.size()) !=
      0) {
    error = lastError();
    return false;
  }
  return true;
}

bool PhZmqSocket::send(const std::vector<std::string> &frames,
                       std::string &error) {
  std::lock_guard lock(_mutex);
  if (!_socket) {
    error = "Not open";
    return false;
  }
  if (frames.empty())
    return true;
  for (size_t i = 0; i < frames.size(); ++i) {
    const int flags = ZMQ_DONTWAIT | (i + 1 < frames.size() ? ZMQ_SNDMORE : 0);
    if (zmq_send(_socket, frames[i].data(), frames[i].size(), flags) < 0) {
      error = zmq_errno() == EAGAIN ? "Nothing to send to now" : lastError();
      return false;
    }
  }
  return true;
}

bool PhZmqSocket::receive(std::vector<std::string> &frames,
                          std::string &error) {
  frames.clear();
  error.clear();
  std::lock_guard lock(_mutex);
  if (!_socket) {
    error = "Not open";
    return false;
  }
  while (true) {
    zmq_msg_t message;
    zmq_msg_init(&message);
    // The first frame may not be there; the rest of a message always is.
    const int flags = frames.empty() ? ZMQ_DONTWAIT : 0;
    if (zmq_msg_recv(&message, _socket, flags) < 0) {
      const int code = zmq_errno();
      zmq_msg_close(&message);
      if (code != EAGAIN)
        error = zmq_strerror(code);
      return false;
    }
    frames.emplace_back(static_cast<const char *>(zmq_msg_data(&message)),
                        zmq_msg_size(&message));
    const bool more = zmq_msg_more(&message);
    zmq_msg_close(&message);
    if (!more)
      return true;
  }
}

void PhZmqSocket::closeAll() {
  std::lock_guard lock(gMutex);
  for (PhZmqSocket *socket : gSockets) {
    std::lock_guard own(socket->_mutex);
    if (socket->_socket) {
      zmq_close(socket->_socket);
      socket->_socket = nullptr;
    }
  }
  if (gContext) {
    // Every socket is closed and none lingers, so this does not wait.
    zmq_ctx_term(gContext);
    gContext = nullptr;
  }
}
