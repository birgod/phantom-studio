#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>

class PH_API PhByteArray {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhByteArray();
  explicit PhByteArray(size_t size);
  PhByteArray(const uint8_t *data, size_t size);
  ~PhByteArray();

  // Movable
  PhByteArray(PhByteArray &&) noexcept;
  PhByteArray &operator=(PhByteArray &&) noexcept;

  // Copyable
  PhByteArray(const PhByteArray &);
  PhByteArray &operator=(const PhByteArray &);

  // Data access
  uint8_t *data();
  const uint8_t *data() const;
  size_t size() const;
  bool empty() const;

  // Capacity management
  void resize(size_t newSize);
  void reserve(size_t capacity);
  void clear();
  void shrinkToFit();

  // Element access
  uint8_t &operator[](size_t index);
  const uint8_t &operator[](size_t index) const;
  uint8_t &at(size_t index);
  const uint8_t &at(size_t index) const;

  // Modification
  void append(const uint8_t *data, size_t size);
  void append(const PhByteArray &other);
  void fill(uint8_t value);
  void copyFrom(const uint8_t *src, size_t srcSize, size_t offset = 0);
};
