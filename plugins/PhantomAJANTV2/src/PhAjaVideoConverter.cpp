#include "PhAjaVideoConverter.hpp"

#include <core/PhYuvConversion.hpp>

#include <algorithm>
#include <limits>

#include <ntv2utils.h>

bool PhAjaVideoConverter::prepare(int width, int height, int destinationStride,
                                  size_t destinationBytes,
                                  NTV2FrameBufferFormat format,
                                  const PhYuvEncoding &encoding) {
  _width = 0;
  _height = 0;
  _destinationStride = 0;
  _paddedPixels = 0;
  _format = NTV2_FBF_INVALID;
  _output.clear();
  _yuv8.clear();
  _yuv10Line.clear();

  if (width <= 0 || height <= 0 || destinationStride <= 0 ||
      destinationBytes < static_cast<size_t>(destinationStride) * height ||
      destinationBytes % sizeof(ULWord) != 0 ||
      (format != NTV2_FBF_8BIT_YCBCR && format != NTV2_FBF_10BIT_YCBCR) ||
      width > std::numeric_limits<int>::max() / 2)
    return false;

  _width = width;
  _height = height;
  _destinationStride = destinationStride;
  _format = format;
  _encoding = encoding;
  _output.assign(destinationBytes / sizeof(ULWord), 0);

  if (format == NTV2_FBF_8BIT_YCBCR)
    return destinationStride >= width * 2;

  // AJA's packed 10-bit YCbCr layout is v210: every six pixels occupy four
  // 32-bit words. Frame-buffer row pitches pad widths such as 1280 to the next
  // complete group, and the packer expects those padding samples to exist.
  if (destinationStride % (4 * static_cast<int>(sizeof(ULWord))) != 0)
    return false;
  _paddedPixels =
      destinationStride / (4 * static_cast<int>(sizeof(ULWord))) * 6;
  if (_paddedPixels < width)
    return false;

  _yuv8.resize(static_cast<size_t>(width) * height * 2);
  _yuv10Line.resize(static_cast<size_t>(_paddedPixels) * 2);
  for (int pixel = 0; pixel < _paddedPixels; pixel += 2) {
    const size_t sample = static_cast<size_t>(pixel) * 2;
    _yuv10Line[sample] = 512;     // Cb
    _yuv10Line[sample + 1] = 64;  // Y black
    _yuv10Line[sample + 2] = 512; // Cr
    _yuv10Line[sample + 3] = 64;  // Y black
  }
  return true;
}

bool PhAjaVideoConverter::convert(const uint8_t *bgra) {
  if (!bgra || _output.empty())
    return false;

  if (_format == NTV2_FBF_8BIT_YCBCR)
    return phConvertBgraToUyvy(bgra, _width * 4,
                               reinterpret_cast<uint8_t *>(_output.data()),
                               _destinationStride, _width, _height, _encoding);

  if (_format != NTV2_FBF_10BIT_YCBCR || _yuv8.empty() || _yuv10Line.empty())
    return false;
  if (!phConvertBgraToUyvy(bgra, _width * 4, _yuv8.data(), _width * 2, _width,
                           _height, _encoding))
    return false;

  for (int row = 0; row < _height; ++row) {
    const uint8_t *source =
        _yuv8.data() + static_cast<size_t>(row) * _width * 2;
    for (int sample = 0; sample < _width * 2; ++sample)
      _yuv10Line[static_cast<size_t>(sample)] =
          static_cast<UWord>(source[sample]) << 2;

    auto *destination = reinterpret_cast<ULWord *>(
        reinterpret_cast<uint8_t *>(_output.data()) +
        static_cast<size_t>(row) * _destinationStride);
    PackLine_16BitYUVto10BitYUV(_yuv10Line.data(), destination,
                                static_cast<ULWord>(_paddedPixels));
  }
  return true;
}
