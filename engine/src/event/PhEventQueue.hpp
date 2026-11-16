#pragma once

#include "event/PhEvent.hpp"
#include "reflection/PhApi.hpp"

#include <functional>
#include <memory>
#include <vector>

class PH_API PhEventQueue {
public:
  PhEventQueue();
  ~PhEventQueue();

  PhEventQueue(const PhEventQueue &) = delete;
  PhEventQueue &operator=(const PhEventQueue &) = delete;

  void enqueue(PhEventEnvelope event);
  void drain(const std::function<void(const PhEventEnvelope &)> &callback);
  // Everything queued so far, leaving the queue empty.
  std::vector<PhEventEnvelope> take();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
