#pragma once

#include "PhApi.hpp"
#include <cstdint>
#include <functional>
#include <string>
#include <thread>

class PH_API PhThread {
public:
  enum class Priority { Low, Normal, High };

  PhThread();
  ~PhThread();

  PhThread(const PhThread &) = delete;
  PhThread &operator=(const PhThread &) = delete;
  PhThread(PhThread &&) noexcept;
  PhThread &operator=(PhThread &&) noexcept;

  void start(std::function<void()> func);
  void join();
  bool joinable() const;
  void detach();

  void setName(const std::string &name);
  void setPriority(Priority priority);

  static uint32_t hardwareConcurrency();

private:
  std::thread _thread;
};
