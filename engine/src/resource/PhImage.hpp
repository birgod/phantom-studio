#pragma once

#include "PhApi.hpp"
#include "PhResource.hpp"

class PH_API PhImage : public PhResource {
public:
  enum class Format {
    Unknown = 0,
    R8 = 1,   // Grayscale
    RGB8 = 3, // RGB
    RGBA8 = 4 // RGBA
  };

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
  bool load(const char *filepath);
  bool load(const uint8_t *data, size_t size);

  // Modification
  void fill(uint8_t r, uint8_t g = 0, uint8_t b = 0, uint8_t a = 255);
  void clear();

private:
  void updateResourceSize();
};
