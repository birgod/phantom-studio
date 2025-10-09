#pragma once

#include "PhApi.hpp"
#include <cstdint>
#include <functional>

enum class PhGpuResourceState : uint8_t { Pending, Ready, Invalid };

class PH_API PhGpuHandle {
  uint64_t _id;

public:
  constexpr PhGpuHandle() noexcept : _id(0) {}
  constexpr explicit PhGpuHandle(uint64_t id) noexcept : _id(id) {}

  [[nodiscard]] constexpr uint64_t id() const noexcept { return _id; }
  [[nodiscard]] constexpr bool isValid() const noexcept { return _id != 0; }

  constexpr auto operator<=>(const PhGpuHandle &) const noexcept = default;
  constexpr bool operator==(const PhGpuHandle &) const noexcept = default;

  [[nodiscard]] constexpr explicit operator bool() const noexcept {
    return isValid();
  }

  [[nodiscard]] constexpr operator uint64_t() const noexcept { return _id; }

  [[nodiscard]] static consteval PhGpuHandle Invalid() noexcept {
    return PhGpuHandle(0);
  }
};

template <> struct std::hash<PhGpuHandle> {
  [[nodiscard]] size_t operator()(const PhGpuHandle &handle) const noexcept {
    return std::hash<uint64_t>{}(handle.id());
  }
};
