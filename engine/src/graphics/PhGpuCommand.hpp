#pragma once

#include "PhApi.hpp"
#include <functional>
#include <memory>

class PH_API PhGpuCommand {
public:
  enum class Type {
    Immediate, // Execute immediately, wait for result
    Deferred   // Can be batched, executed on flush
  };

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGpuCommand();
  explicit PhGpuCommand(Type type);
  ~PhGpuCommand();

  PhGpuCommand(PhGpuCommand &&) noexcept;
  PhGpuCommand &operator=(PhGpuCommand &&) noexcept;
  PhGpuCommand(const PhGpuCommand &) = delete;
  PhGpuCommand &operator=(const PhGpuCommand &) = delete;

  Type getType() const;
  void setType(Type type);

  void setExecuteFunc(std::function<void()> func);
  void execute();
};
