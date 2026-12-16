#include "network/PhHttpPendingReply.hpp"

bool PhHttpPendingReply::answer(int status, std::string body,
                                std::string contentType) {
  PhHttpServer::Reply reply;
  reply.set(status, std::move(body), std::move(contentType));
  return answer(std::move(reply));
}

bool PhHttpPendingReply::answer(PhHttpServer::Reply reply) {
  {
    std::lock_guard lock(_mutex);
    if (_closed || _reply)
      return false;
    _reply = std::move(reply);
  }
  _answered.notify_all();
  return true;
}

bool PhHttpPendingReply::isOpen() const {
  std::lock_guard lock(_mutex);
  return !_closed && !_reply;
}

std::optional<PhHttpServer::Reply> PhHttpPendingReply::answered() const {
  std::lock_guard lock(_mutex);
  return _reply;
}

void PhHttpPendingReply::close() {
  {
    std::lock_guard lock(_mutex);
    _closed = true;
  }
  _answered.notify_all();
}

std::optional<PhHttpServer::Reply>
PhHttpPendingReply::wait(std::chrono::duration<double> timeout,
                         bool &timedOut) {
  std::unique_lock lock(_mutex);
  timedOut =
      !_answered.wait_for(lock, timeout, [&] { return _reply || _closed; });
  _closed = true;
  return _reply;
}

bool PhHttpPendingReply::isClosed() const {
  std::lock_guard lock(_mutex);
  return _closed;
}
