#include "network/PhMemoryTransport.hpp"

#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>

struct PhMemoryTransport::Channel {
  std::mutex mutex;
  std::condition_variable cv;
  std::deque<std::string> queue;
  bool closed = false;
};

PhMemoryTransport::PhMemoryTransport(std::shared_ptr<Channel> in,
                                     std::shared_ptr<Channel> out)
    : _in(std::move(in)), _out(std::move(out)) {}

PhMemoryTransport::~PhMemoryTransport() { close(); }

PhMemoryTransport::Pair PhMemoryTransport::createPair() {
  auto a = std::make_shared<Channel>();
  auto b = std::make_shared<Channel>();
  // First end reads a / writes b; second end reads b / writes a.
  std::unique_ptr<PhMemoryTransport> first(new PhMemoryTransport(a, b));
  std::unique_ptr<PhMemoryTransport> second(new PhMemoryTransport(b, a));
  return {std::move(first), std::move(second)};
}

bool PhMemoryTransport::send(const std::string &message) {
  std::lock_guard<std::mutex> lock(_out->mutex);
  if (_out->closed) {
    return false;
  }
  _out->queue.push_back(message);
  _out->cv.notify_one();
  return true;
}

bool PhMemoryTransport::receive(std::string &message) {
  std::unique_lock<std::mutex> lock(_in->mutex);
  _in->cv.wait(lock, [this] { return !_in->queue.empty() || _in->closed; });
  if (_in->queue.empty()) {
    return false;
  }
  message = std::move(_in->queue.front());
  _in->queue.pop_front();
  return true;
}

void PhMemoryTransport::close() {
  {
    std::lock_guard<std::mutex> lock(_in->mutex);
    _in->closed = true;
    _in->cv.notify_all();
  }
  {
    std::lock_guard<std::mutex> lock(_out->mutex);
    _out->closed = true;
    _out->cv.notify_all();
  }
}
