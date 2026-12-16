#pragma once

#include "network/PhHttpServer.hpp"
#include "reflection/PhApi.hpp"

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <string>

// A request held open until something else answers it -- a workflow, from its
// own thread -- or it gives up. The first answer is the one sent; any thread.
class PH_API PhHttpPendingReply {
public:
  // False when it was answered already, or gave up waiting.
  bool answer(int status, std::string body, std::string contentType);
  bool answer(PhHttpServer::Reply reply);
  bool isOpen() const;
  // The answer, once there is one, without taking it.
  std::optional<PhHttpServer::Reply> answered() const;

  // Nothing is waited for any more: what waits ends without an answer.
  void close();
  // On the server's thread: the answer, or nullopt when it was closed or
  // `timeout` passed (`timedOut`); it is closed after.
  std::optional<PhHttpServer::Reply> wait(std::chrono::duration<double> timeout,
                                          bool &timedOut);
  bool isClosed() const;

private:
  mutable std::mutex _mutex;
  std::condition_variable _answered;
  std::optional<PhHttpServer::Reply> _reply;
  bool _closed = false;
};
