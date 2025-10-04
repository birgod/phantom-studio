#include "PhByteArray.hpp"
#include "PhReflection.hpp"
#include <algorithm>
#include <cstring>
#include <vector>

struct PhByteArray::Impl {
  std::vector<uint8_t> data;
};

PhByteArray::PhByteArray() : _impl(std::make_unique<Impl>()) {}

PhByteArray::PhByteArray(size_t size) : _impl(std::make_unique<Impl>()) {
  _impl->data.resize(size);
}

PhByteArray::PhByteArray(const uint8_t *data, size_t size)
    : _impl(std::make_unique<Impl>()) {
  _impl->data.resize(size);
  if (data && size > 0) {
    std::memcpy(_impl->data.data(), data, size);
  }
}

PhByteArray::~PhByteArray() = default;

PhByteArray::PhByteArray(PhByteArray &&) noexcept = default;
PhByteArray &PhByteArray::operator=(PhByteArray &&) noexcept = default;

PhByteArray::PhByteArray(const PhByteArray &other)
    : _impl(std::make_unique<Impl>()) {
  _impl->data = other._impl->data;
}

PhByteArray &PhByteArray::operator=(const PhByteArray &other) {
  if (this != &other) {
    _impl->data = other._impl->data;
  }
  return *this;
}

uint8_t *PhByteArray::data() { return _impl->data.data(); }

const uint8_t *PhByteArray::data() const { return _impl->data.data(); }

size_t PhByteArray::size() const { return _impl->data.size(); }

bool PhByteArray::empty() const { return _impl->data.empty(); }

void PhByteArray::resize(size_t newSize) { _impl->data.resize(newSize); }

void PhByteArray::reserve(size_t capacity) { _impl->data.reserve(capacity); }

void PhByteArray::clear() { _impl->data.clear(); }

void PhByteArray::shrinkToFit() { _impl->data.shrink_to_fit(); }

uint8_t &PhByteArray::operator[](size_t index) { return _impl->data[index]; }

const uint8_t &PhByteArray::operator[](size_t index) const {
  return _impl->data[index];
}

uint8_t &PhByteArray::at(size_t index) { return _impl->data.at(index); }

const uint8_t &PhByteArray::at(size_t index) const {
  return _impl->data.at(index);
}

void PhByteArray::append(const uint8_t *data, size_t size) {
  if (data && size > 0) {
    size_t oldSize = _impl->data.size();
    size_t newSize = oldSize + size;

    // Smart reserve: if capacity is insufficient, reserve more
    if (newSize > _impl->data.capacity()) {
      size_t newCapacity = std::max(newSize, _impl->data.capacity() * 2);
      _impl->data.reserve(newCapacity);
    }

    _impl->data.resize(newSize);
    std::memcpy(_impl->data.data() + oldSize, data, size);
  }
}

void PhByteArray::append(const PhByteArray &other) {
  append(other.data(), other.size());
}

void PhByteArray::fill(uint8_t value) {
  std::fill(_impl->data.begin(), _impl->data.end(), value);
}

void PhByteArray::copyFrom(const uint8_t *src, size_t srcSize, size_t offset) {
  if (!src || srcSize == 0)
    return;

  size_t requiredSize = offset + srcSize;
  if (requiredSize > _impl->data.size()) {
    // Smart reserve before resize
    if (requiredSize > _impl->data.capacity()) {
      size_t newCapacity = std::max(requiredSize, _impl->data.capacity() * 2);
      _impl->data.reserve(newCapacity);
    }
    _impl->data.resize(requiredSize);
  }

  std::memcpy(_impl->data.data() + offset, src, srcSize);
}

// Registration
PH_REGISTRATION {
  PhType<PhByteArray>("PhByteArray")
      .constructor<>()
      .constructor<size_t>()
      .readonly_property("size", &PhByteArray::size)
      .readonly_property("empty", &PhByteArray::empty)
      .method("resize", &PhByteArray::resize)
      .method("reserve", &PhByteArray::reserve)
      .method("clear", &PhByteArray::clear)
      .method("shrinkToFit", &PhByteArray::shrinkToFit)
      .method("fill", &PhByteArray::fill)
      .method("append", PhOverload<void(const uint8_t *, size_t)>::of(
                            &PhByteArray::append))
      .method("append",
              PhOverload<void(const PhByteArray &)>::of(&PhByteArray::append));
}
