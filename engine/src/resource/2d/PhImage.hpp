#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhImageCodec.hpp"
#include "PhResource.hpp"

class PH_API PhImage : public PhResource {
public:
  enum class Format { Unknown = 0, R8 = 1, RGB8 = 3, RGBA8 = 4 };

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhImage();
  PhImage(int width, int height, Format format);
  explicit PhImage(const char *filepath);
  PhImage(const uint8_t *data, size_t size);
  ~PhImage() override;

  PhImage(PhImage &&) noexcept;
  PhImage &operator=(PhImage &&) noexcept;
  PhImage(const PhImage &) = delete;
  PhImage &operator=(const PhImage &) = delete;

  // Image properties
  int width() const;
  int height() const;
  Format format() const;
  int channels() const;
  int bytesPerPixel() const;
  size_t totalBytes() const;

  // Data access
  uint8_t *data();
  const uint8_t *data() const;
  bool isValid() const;

  // Loading
  bool load(const char *filepath,
            const PhImageDecodeParams &params = {});
  bool load(const uint8_t *data, size_t size,
            const PhImageDecodeParams &params = {});

  // Modification
  void resize(int width, int height, Format format);
  void fill(const PhColor &color);
  void fill(uint8_t r, uint8_t g = 0, uint8_t b = 0, uint8_t a = 255);
  void clear();

  // Pixel access
  PhColor getPixel(int x, int y) const;
  void setPixel(int x, int y, const PhColor &color);

  // Static factory
  static std::shared_ptr<PhImage> createSolid(int width, int height,
                                              const PhColor &color);

private:
  bool applyResult(PhImageDecodeResult &&result);
};
