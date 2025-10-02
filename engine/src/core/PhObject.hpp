#pragma once

#include "PhApi.hpp"
#include <cstdint>
#include <memory>
#include <string>

class PH_API PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  explicit PhObject(int64_t id = -1);
  virtual ~PhObject();

  PhObject(PhObject &&) noexcept;
  PhObject &operator=(PhObject &&) noexcept;
  PhObject(const PhObject &) = delete;
  PhObject &operator=(const PhObject &) = delete;

  int64_t getId() const;
  const std::string &getName() const;
  void setName(const std::string &name);

  bool isEnabled() const;
  void setEnabled(bool enabled);
};
