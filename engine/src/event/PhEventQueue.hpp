#pragma once

#include "PhApi.hpp"
#include "PhEvent.hpp"
#include <functional>
#include <memory>

class PH_API PhEventQueue {
public:
  PhEventQueue();
  ~PhEventQueue();

  PhEventQueue(const PhEventQueue &) = delete;
  PhEventQueue &operator=(const PhEventQueue &) = delete;

  void enqueue(PhEventEnvelope event);
  void drain(const std::function<void(const PhEventEnvelope &)> &callback);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
