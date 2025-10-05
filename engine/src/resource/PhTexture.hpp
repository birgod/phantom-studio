#pragma once

#include "PhApi.hpp"
#include "PhResource.hpp"
#include <cstdint>

class PH_API PhTexture : public PhResource {
public:
  enum class Filter { Nearest = 0, Linear = 1, Trilinear = 2 };
  enum class Wrap { Repeat = 0, Clamp = 1, Mirror = 2 };
  enum class Format {
    Unknown = 0,
    R8 = 1,
    RGB8 = 3,
    RGBA8 = 4,
    R16F = 10,
    RGBA16F = 11,
    R32F = 20,
    RGBA32F = 21
  };

  PhTexture() = default;
  virtual ~PhTexture() = default;

  // Enable move operations
  PhTexture(PhTexture &&) noexcept = default;
  PhTexture &operator=(PhTexture &&) noexcept = default;

  // Disable copy operations
  PhTexture(const PhTexture &) = delete;
  PhTexture &operator=(const PhTexture &) = delete;

  // Pure virtual interface
  virtual int width() const = 0;
  virtual int height() const = 0;
  virtual Format format() const = 0;
  virtual uint16_t getNativeHandle() const = 0;
  virtual bool isValid() const = 0;

  // Common filtering & wrapping interface
  virtual void setFilterMode(Filter min, Filter mag) = 0;
  virtual Filter getMinFilter() const = 0;
  virtual Filter getMagFilter() const = 0;

  virtual void setWrapMode(Wrap u, Wrap v) = 0;
  virtual Wrap getWrapU() const = 0;
  virtual Wrap getWrapV() const = 0;

protected:
  static uint32_t buildSamplerFlags(Filter min, Filter mag, Wrap u, Wrap v);
};
