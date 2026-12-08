#include "PhAjaVideoConverter.hpp"

#include <core/PhYuvConversion.hpp>

#include <limits>

bool PhAjaVideoConverter::prepare(int width, int height, int destinationStride,
                                  size_t destinationBytes,
                                  NTV2FrameBufferFormat format,
                                  const PhYuvEncoding &encoding,
                                  bool tenBitSource) {
  _width = 0;
  _height = 0;
  _destinationStride = 0;
  _format = NTV2_FBF_INVALID;
  _output.clear();

  if (width <= 0 || height <= 0 || destinationStride <= 0 ||
      destinationBytes < static_cast<size_t>(destinationStride) * height ||
      destinationBytes % sizeof(ULWord) != 0 ||
      (format != NTV2_FBF_8BIT_YCBCR && format != NTV2_FBF_10BIT_YCBCR) ||
      (tenBitSource && format != NTV2_FBF_10BIT_YCBCR) ||
      width > std::numeric_limits<int>::max() / 2)
    return false;

  _width = width;
  _height = height;
  _destinationStride = destinationStride;
  _format = format;
  _encoding = encoding;
  _tenBitSource = tenBitSource;
  _output.assign(destinationBytes / sizeof(ULWord), 0);

  if (format == NTV2_FBF_8BIT_YCBCR)
    return destinationStride >= width * 2;

  // AJA's packed 10-bit YCbCr layout is v210: every six pixels occupy four
  // 32-bit words. Frame-buffer row pitches pad widths such as 1280 to the next
  // complete group, and the card reads those padding groups too: they are
  // black, written once here. The conversion leaves them be.
  constexpr int kGroupBytes = 4 * static_cast<int>(sizeof(ULWord));
  if (destinationStride % kGroupBytes != 0 ||
      destinationStride / kGroupBytes * 6 < width)
    return false;
  constexpr ULWord kChromaLuma = 512 | 64 << 10 | 512 << 20; // Cb Y Cr
  constexpr ULWord kLumaChroma = 64 | 512 << 10 | 64 << 20;  // Y C Y
  for (size_t word = 0; word < _output.size(); ++word)
    _output[word] = word % 2 == 0 ? kChromaLuma : kLumaChroma;
  return true;
}

bool PhAjaVideoConverter::convert(const uint8_t *pixels) {
  if (!pixels || _output.empty())
    return false;
  auto *destination = reinterpret_cast<uint8_t *>(_output.data());
  if (_format == NTV2_FBF_8BIT_YCBCR)
    return phConvertBgraToUyvy(pixels, _width * 4, destination,
                               _destinationStride, _width, _height, _encoding);
  if (_format == NTV2_FBF_10BIT_YCBCR && _tenBitSource)
    return phConvertRgb10a2ToV210(pixels, _width * 4, destination,
                                  _destinationStride, _width, _height,
                                  _encoding);
  if (_format == NTV2_FBF_10BIT_YCBCR)
    return phConvertBgraToV210(pixels, _width * 4, destination,
                               _destinationStride, _width, _height, _encoding);
  return false;
}
