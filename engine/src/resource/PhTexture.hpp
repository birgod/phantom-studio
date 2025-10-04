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

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTexture();
  ~PhTexture() override;

  PhTexture(PhTexture &&) noexcept;
  PhTexture &operator=(PhTexture &&) noexcept;
  PhTexture(const PhTexture &) = delete;
  PhTexture &operator=(const PhTexture &) = delete;

  // Lifecycle (PhResource override)
  void start() override;
  void stop() override;

  // Properties
  int width() const;
  int height() const;
  Format format() const;

  // Filtering & Wrapping
  void setFilterMode(Filter min, Filter mag);
  Filter getMinFilter() const;
  Filter getMagFilter() const;

  void setWrapMode(Wrap u, Wrap v);
  Wrap getWrapU() const;
  Wrap getWrapV() const;

  // Native handle
  uint16_t getNativeHandle() const;
  bool isValid() const;

protected:
  // For derived classes to implement texture upload
  virtual void uploadToGPU();

  // For derived classes to set texture data
  void setTextureData(int width, int height, Format format, const void *data,
                      size_t size);
};
