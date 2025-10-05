#pragma once

#include "PhTexture.hpp"
#include <bgfx/bgfx.h>
#include <memory>
#include <string>

class PhImage;

class PH_API PhTexture2d : public PhTexture {
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTexture2d();
  explicit PhTexture2d(int width, int height, Format format);
  ~PhTexture2d() override;

  PhTexture2d(PhTexture2d &&) noexcept;
  PhTexture2d &operator=(PhTexture2d &&) noexcept;
  PhTexture2d(const PhTexture2d &) = delete;
  PhTexture2d &operator=(const PhTexture2d &) = delete;

  // PhResource interface
  void start() override;
  void stop() override;

  // PhTexture interface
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

  // PhTexture2d specific methods
  void uploadFromImage(const PhImage &image);
  void create(int width, int height, Format format, const void *data = nullptr);
  bool loadFromFile(const std::string &path);

private:
  void uploadToGPU(int width, int height, Format format, const void *data,
                   size_t size);
  static bgfx::TextureFormat::Enum convertFormat(Format format);
  static Format convertFromImageFormat(int imageFormat);
};
