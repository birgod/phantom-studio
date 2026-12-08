#pragma once

#include <core/PhImage.hpp>

#include <cstddef>
#include <cstdint>
#include <vector>

#include <ntv2enums.h>

// Converts the compositor's download into an AJA YCbCr frame buffer, with the
// signal's matrix (phAjaYuvEncoding). The download is BGRA8, or RGB10A2 for an
// HDR signal (`tenBitSource`), which only 10-bit YCbCr carries. The frame
// buffer is retained from frame to frame.
class PhAjaVideoConverter {
public:
  bool prepare(int width, int height, int destinationStride,
               size_t destinationBytes, NTV2FrameBufferFormat format,
               const PhYuvEncoding &encoding, bool tenBitSource = false);
  bool convert(const uint8_t *pixels);

  ULWord *data() { return _output.data(); }
  size_t size() const { return _output.size() * sizeof(ULWord); }

private:
  int _width = 0;
  int _height = 0;
  int _destinationStride = 0;
  NTV2FrameBufferFormat _format = NTV2_FBF_INVALID;
  PhYuvEncoding _encoding;
  bool _tenBitSource = false;
  std::vector<ULWord> _output;
};
