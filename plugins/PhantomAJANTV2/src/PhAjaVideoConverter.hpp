#pragma once

#include <core/PhImage.hpp>

#include <cstddef>
#include <cstdint>
#include <vector>

#include <ntv2enums.h>

// Converts the compositor's BGRA8 download into an AJA YCbCr frame buffer,
// with the signal's matrix (phAjaYuvEncoding). Scratch storage is retained so
// the output thread does not allocate per frame.
class PhAjaVideoConverter {
public:
  bool prepare(int width, int height, int destinationStride,
               size_t destinationBytes, NTV2FrameBufferFormat format,
               const PhYuvEncoding &encoding);
  bool convert(const uint8_t *bgra);

  ULWord *data() { return _output.data(); }
  size_t size() const { return _output.size() * sizeof(ULWord); }

private:
  int _width = 0;
  int _height = 0;
  int _destinationStride = 0;
  int _paddedPixels = 0;
  NTV2FrameBufferFormat _format = NTV2_FBF_INVALID;
  PhYuvEncoding _encoding;
  std::vector<ULWord> _output;
  std::vector<uint8_t> _yuv8;
  std::vector<UWord> _yuv10Line;
};
