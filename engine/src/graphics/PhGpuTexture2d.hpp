#pragma once

#include "PhGpuHandle.hpp"
#include "PhGpuTexture.hpp"
#include <memory>
#include <string>

class PhImage;
class PhGpuGraphics;

class PH_API PhGpuTexture2d : public PhGpuTexture {
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGpuTexture2d();
  explicit PhGpuTexture2d(int width, int height, Format format);
  ~PhGpuTexture2d() override;

  PhGpuTexture2d(PhGpuTexture2d &&) noexcept;
  PhGpuTexture2d &operator=(PhGpuTexture2d &&) noexcept;
  PhGpuTexture2d(const PhGpuTexture2d &) = delete;
  PhGpuTexture2d &operator=(const PhGpuTexture2d &) = delete;

  int width() const override;
  int height() const override;
  Format format() const override;
  uint16_t getNativeHandle() const override;
  bool isValid() const override;

  void setFilterMode(Filter min, Filter mag) override;
  Filter getMinFilter() const override;
  Filter getMagFilter() const override;

  void setWrapMode(Wrap u, Wrap v) override;
  Wrap getWrapU() const override;
  Wrap getWrapV() const override;

  void uploadFromImage(const PhImage &image);
  void create(int width, int height, Format format, const void *data = nullptr);
  bool loadFromFile(const std::string &path);
  void destroy();

  bool isReady() const;
  void waitUntilReady();

  PhGpuHandle getHandle() const;
};
