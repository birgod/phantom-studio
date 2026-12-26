#include "codec/movie/impl/PhProResEncoder.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <numeric>
#include <thread>

namespace {
// The most macroblocks a slice has, as a power of two.
constexpr int kSliceShift = 3;
constexpr int kSlice = 1 << kSliceShift;
constexpr int kBlock = 64;
// Every coefficient is weighed the same: it is also what no matrix means.
constexpr int kWeight = 4;
constexpr int kCoarsest = 224;
// Bits a macroblock at the rates the format is known by: 220 Mbit/s for HQ and
// 330 for 4444, at 1920x1080 and 29.97 frames.
constexpr double kBits422 = 900.0;
constexpr double kBits444 = 1350.0;

// Where the coefficient at [v][u] stands among those of its block.
constexpr uint8_t kScan[kBlock] = {
    0,  1,  4,  5,  16, 17, 21, 22, 2,  3,  6,  7,  18, 20, 23, 28,
    8,  9,  12, 13, 19, 24, 27, 29, 10, 11, 14, 15, 25, 26, 30, 31,
    32, 33, 37, 38, 45, 46, 53, 54, 34, 36, 39, 44, 47, 52, 55, 60,
    35, 40, 43, 48, 51, 56, 59, 61, 41, 42, 49, 50, 57, 58, 62, 63};

int scaleOf(int quantizer) {
  return quantizer <= 128 ? quantizer : 128 + 4 * (quantizer - 128);
}

// What is written, or only how long it would be.
class Counter {
public:
  void put(uint32_t, int count) { _bits += static_cast<uint64_t>(count); }
  uint64_t bits() const { return _bits; }

private:
  uint64_t _bits = 0;
};

class Writer {
public:
  explicit Writer(std::vector<uint8_t> &bytes) : _bytes(bytes) {}
  // At most 32 of them, the first one first.
  void put(uint32_t value, int count) {
    _held = (_held << count) | value;
    _count += count;
    while (_count >= 8) {
      _count -= 8;
      _bytes.push_back(static_cast<uint8_t>(_held >> _count));
    }
  }
  void align() {
    if (_count > 0)
      put(0, 8 - _count);
  }

private:
  std::vector<uint8_t> &_bytes;
  uint64_t _held = 0;
  int _count = 0;
};

// Small numbers by a Golomb-Rice code and the others by an exponential one.
struct Book {
  int lastRice = 0;
  int rice = 0;
  int exponential = 0;
};
constexpr Book exponential(int order) { return {0, order, order + 1}; }

template <typename Out> void putNumber(Out &out, const Book &book, uint32_t n) {
  const uint32_t others = static_cast<uint32_t>(book.lastRice + 1) << book.rice;
  if (n < others) {
    const uint32_t one = 1u << book.rice;
    out.put(one | (n & (one - 1)),
            static_cast<int>(n >> book.rice) + 1 + book.rice);
    return;
  }
  const uint32_t value = n - others + (1u << book.exponential);
  const int length = std::bit_width(value);
  out.put(value, book.lastRice + length - book.exponential + length);
}

constexpr uint32_t numberOf(int value) {
  return value >= 0 ? 2u * static_cast<uint32_t>(value)
                    : 2u * static_cast<uint32_t>(-value) - 1u;
}

// By the difference before.
constexpr Book kDifference[] = {
    exponential(0), exponential(1), {1, 2, 3}, exponential(3)};
// By the run before.
constexpr Book kRun[] = {
    {2, 0, 1},      {2, 0, 1},      {1, 0, 1},      {1, 0, 1},
    exponential(0), {1, 1, 2},      {1, 1, 2},      {1, 1, 2},
    {1, 1, 2},      exponential(1), exponential(1), exponential(1),
    exponential(1), exponential(1), exponential(1), exponential(2)};
// By the level before.
constexpr Book kLevel[] = {{2, 0, 2},      {1, 0, 1},      {2, 0, 1},
                           exponential(0), exponential(1), exponential(1),
                           exponential(1), exponential(1), exponential(2)};

// The coefficients of `blocks` blocks: the first of each, the second of each...
template <typename Out>
void putCoefficients(Out &out, const int16_t *values, int blocks) {
  int before = values[0];
  int difference = 3;
  putNumber(out, exponential(5), numberOf(before));
  for (int i = 1; i < blocks; ++i) {
    const int next = values[i] - before;
    putNumber(out, kDifference[std::min(std::abs(difference), 3)],
              numberOf(difference < 0 ? -next : next));
    difference = next;
    before = values[i];
  }

  const int count = blocks * kBlock;
  int run = 4, level = 1, last = blocks - 1;
  for (int i = blocks; i < count;) {
    // Most of them are zero.
    if ((i & 3) == 0) {
      uint64_t four;
      std::memcpy(&four, values + i, sizeof(four));
      if (four == 0) {
        i += 4;
        continue;
      }
    }
    if (const int value = values[i]; value != 0) {
      const int zeros = i - last - 1;
      const int size = std::abs(value) - 1;
      putNumber(out, kRun[std::min(run, 15)], static_cast<uint32_t>(zeros));
      putNumber(out, kLevel[std::min(level, 8)], static_cast<uint32_t>(size));
      out.put(value < 0 ? 1 : 0, 1);
      run = zeros;
      level = size;
      last = i;
    }
    ++i;
  }
}

void putAlpha(Writer &out, const uint16_t *values, int count) {
  constexpr int kLongest = 2048;
  int before = -1;
  for (int i = 0; i < count;) {
    const int value = values[i];
    int run = 1;
    while (i + run < count && run < kLongest && values[i + run] == value)
      ++run;
    const int difference = value - before;
    if (difference != 0 && std::abs(difference) <= 64)
      out.put(static_cast<uint32_t>((std::abs(difference) - 1) * 2 +
                                    (difference < 0 ? 1 : 0)),
              8);
    else
      out.put(0x10000u | (static_cast<uint32_t>(difference) & 0xffffu), 17);
    if (run == 1)
      out.put(1, 1);
    else if (run <= 16)
      out.put(static_cast<uint32_t>(run - 1), 5);
    else
      out.put(static_cast<uint32_t>(run - 1), 16);
    before = value;
    i += run;
  }
}

void quantize(const int16_t *in, int16_t *out, int count, int quantizer) {
  const float scale = 1.0f / static_cast<float>(kWeight * scaleOf(quantizer));
  for (int i = 0; i < count; ++i) {
    const float value = static_cast<float>(in[i]) * scale;
    out[i] = static_cast<int16_t>(
        static_cast<int>(value + (value < 0.0f ? -0.5f : 0.5f)));
  }
}

// Eight cosine transforms side by side, of the columns.
void transformColumns(float (&b)[8][8]) {
  constexpr float c0 = 0.35355339059327376f; // half the cosines of n pi / 16,
  constexpr float c1 = 0.49039264020161522f; // the first by 1 / sqrt 2
  constexpr float c2 = 0.46193976625564337f;
  constexpr float c3 = 0.41573480615127262f;
  constexpr float c5 = 0.27778511650980114f;
  constexpr float c6 = 0.19134171618254492f;
  constexpr float c7 = 0.09754516100806417f;
  for (int i = 0; i < 8; ++i) {
    const float s0 = b[0][i] + b[7][i], d0 = b[0][i] - b[7][i];
    const float s1 = b[1][i] + b[6][i], d1 = b[1][i] - b[6][i];
    const float s2 = b[2][i] + b[5][i], d2 = b[2][i] - b[5][i];
    const float s3 = b[3][i] + b[4][i], d3 = b[3][i] - b[4][i];
    const float e0 = s0 + s3, e1 = s1 + s2, e2 = s0 - s3, e3 = s1 - s2;
    b[0][i] = (e0 + e1) * c0;
    b[4][i] = (e0 - e1) * c0;
    b[2][i] = e2 * c2 + e3 * c6;
    b[6][i] = e2 * c6 - e3 * c2;
    b[1][i] = d0 * c1 + d1 * c3 + d2 * c5 + d3 * c7;
    b[3][i] = d0 * c3 - d1 * c7 - d2 * c1 - d3 * c5;
    b[5][i] = d0 * c5 - d1 * c1 + d2 * c7 + d3 * c3;
    b[7][i] = d0 * c7 - d1 * c5 + d2 * c3 - d3 * c1;
  }
}

void transpose(float (&b)[8][8]) {
  for (int y = 0; y < 8; ++y)
    for (int x = y + 1; x < 8; ++x)
      std::swap(b[y][x], b[x][y]);
}

// The `index`th of `blocks` blocks, into its places among their coefficients.
void transformBlock(const float *in, size_t stride, int16_t *out, int blocks,
                    int index) {
  float b[8][8];
  for (int y = 0; y < 8; ++y)
    std::memcpy(b[y], in + static_cast<size_t>(y) * stride, sizeof(b[y]));
  transformColumns(b);
  transpose(b);
  transformColumns(b);
  int whole[8][8]; // [u][v]
  for (int u = 0; u < 8; ++u)
    for (int v = 0; v < 8; ++v)
      whole[u][v] =
          static_cast<int>(b[u][v] * 8.0f + (b[u][v] < 0.0f ? -0.5f : 0.5f));
  for (int v = 0; v < 8; ++v)
    for (int u = 0; u < 8; ++u)
      out[kScan[v * 8 + u] * blocks + index] =
          static_cast<int16_t>(std::clamp(whole[u][v], -32767, 32767));
}

// A half as a float from 0 to 1; what is no number is 0.
float unit(uint16_t half) {
  const uint32_t size = half & 0x7fffu;
  const float value = std::bit_cast<float>(size << 13) * 0x1p112f;
  const bool isOne = value >= 1.0f;
  const bool isNothing = (half & 0x8000u) != 0 || size > 0x7c00u;
  return isNothing ? 0.0f : isOne ? 1.0f : value;
}

template <typename T> void putBig(std::vector<uint8_t> &bytes, T value) {
  for (int shift = static_cast<int>(sizeof(T)) * 8 - 8; shift >= 0; shift -= 8)
    bytes.push_back(static_cast<uint8_t>(value >> shift));
}
template <typename T> void setBig(uint8_t *bytes, T value) {
  for (int shift = static_cast<int>(sizeof(T)) * 8 - 8; shift >= 0; shift -= 8)
    *bytes++ = static_cast<uint8_t>(value >> shift);
}

int frameRateCode(const PhFrameRatio &rate) {
  constexpr PhFrameRatio kRates[] = {
      {24000, 1001}, {24, 1}, {25, 1},  {30000, 1001},  {30, 1}, {50, 1},
      {60000, 1001}, {60, 1}, {100, 1}, {120000, 1001}, {120, 1}};
  for (size_t i = 0; i < std::size(kRates); ++i)
    if (int64_t{rate.numerator} * kRates[i].denominator ==
        int64_t{kRates[i].numerator} * rate.denominator)
      return static_cast<int>(i) + 1;
  return 0;
}
} // namespace

PhProResEncoder::PhProResEncoder(const PhMovieFormat &format)
    : _format(format), _columns((format.width + 15) / 16),
      _rows((format.height + 15) / 16), _chromaBlocks(format.alpha ? 4 : 2) {
  int left = _columns;
  for (int size = kSlice; left > 0; size /= 2)
    for (; left >= size; left -= size)
      _slices.push_back({_columns - left, size});
  const auto blocks = static_cast<size_t>(_columns) *
                      static_cast<size_t>(_rows) *
                      static_cast<size_t>(4 + 2 * _chromaBlocks);
  _coefficients.resize(blocks * kBlock);
  _alpha.resize(static_cast<size_t>(_rows));
  _coded.resize(static_cast<size_t>(_rows));
  _rowBits.resize(static_cast<size_t>(_rows));
  const double fps = format.frameRate.toFps();
  // A small picture has as much in each macroblock as a larger one in several.
  const int macroblocks = std::max(_columns * _rows, 1620);
  _budget = static_cast<uint64_t>(format.bitrate > 0 && fps > 0.0
                                      ? format.bitrate / fps
                                      : (format.alpha ? kBits444 : kBits422) *
                                            macroblocks);
}

// Each as a thread is free for it, for some have far more in them than others.
template <typename Work> void PhProResEncoder::eachRow(Work work) {
  // Below this a thread costs more than it brings.
  constexpr int kFewestToShare = 1000;
  const int shares =
      _columns * _rows < kFewestToShare
          ? 1
          : std::clamp(static_cast<int>(std::thread::hardware_concurrency()), 1,
                       _rows);
  std::atomic<int> next = 0;
  const auto take = [&] {
    for (int row = next++; row < _rows; row = next++)
      work(row);
  };
  std::vector<std::jthread> others;
  others.reserve(static_cast<size_t>(shares - 1));
  for (int i = 1; i < shares; ++i)
    others.emplace_back(take);
  take();
}

const std::vector<uint8_t> &PhProResEncoder::encode(const uint16_t *pixels) {
  eachRow([&](int row) { transformRow(pixels, row); });
  _quantizer = finestWithin(_budget);
  // Judged by a part of the picture, it may come out too long.
  for (;;) {
    eachRow([&](int row) { writeRow(row, _quantizer); });
    uint64_t length = 0;
    for (size_t row = 0; row < _coded.size(); ++row)
      length += _coded[row].bytes.size() - _alpha[row].bytes.size();
    if (length * 8 <= _budget + _budget / 10 || _quantizer >= kCoarsest)
      break;
    ++_quantizer;
  }
  writeFrame();
  return _frame;
}

// The signal as brightness and two differences of colour, and those as cosines.
void PhProResEncoder::transformRow(const uint16_t *pixels, int row) {
  const int width = _format.width;
  const auto across = static_cast<size_t>(_columns) * 16;
  const bool isWide = _format.color.primaries == PhColorPrimaries::BT2020;
  const float kr = isWide ? 0.2627f : 0.2126f;
  const float kb = isWide ? 0.0593f : 0.0722f;
  const float kg = 1.0f - kr - kb;
  const float toBlue = 0.5f / (1.0f - kb), toRed = 0.5f / (1.0f - kr);

  thread_local std::vector<float> room;
  room.resize(across * 16 * 4);
  float *planes[4]; // R, G, B and A; then Y, Cb and Cr
  for (size_t p = 0; p < 4; ++p)
    planes[p] = room.data() + p * across * 16;

  for (int y = 0; y < 16; ++y) {
    const auto line =
        static_cast<size_t>(std::min(row * 16 + y, _format.height - 1));
    const uint16_t *in = pixels + line * static_cast<size_t>(width) * 4;
    for (size_t p = 0; p < 4; ++p) {
      float *out = planes[p] + static_cast<size_t>(y) * across;
      for (int x = 0; x < width; ++x)
        out[x] = unit(in[static_cast<size_t>(x) * 4 + p]);
      std::fill(out + width, out + across, out[width - 1]);
    }
  }

  if (_format.alpha) {
    auto &alpha = _alpha[static_cast<size_t>(row)];
    alpha.bytes.clear();
    alpha.sizes.clear();
    const int lines = std::min(16, _format.height - row * 16);
    std::array<uint16_t, kSlice * 16 * 16> values;
    for (const Slice &slice : _slices) {
      uint16_t *out = values.data();
      for (int y = 0; y < lines; ++y) {
        const float *a = planes[3] + static_cast<size_t>(y) * across +
                         static_cast<size_t>(slice.first) * 16;
        for (int x = 0; x < slice.count * 16; ++x)
          *out++ = static_cast<uint16_t>(a[x] * 65535.0f + 0.5f);
      }
      const size_t before = alpha.bytes.size();
      Writer writer(alpha.bytes);
      putAlpha(writer, values.data(), slice.count * 16 * lines);
      writer.align();
      alpha.sizes.push_back(static_cast<uint32_t>(alpha.bytes.size() - before));
    }

    // The colour is written unscaled. Where nothing is seen it is what is
    // around it: an edge to black there would cost bits and show at the sides
    // of what is seen.
    for (int column = 0; column < _columns; ++column) {
      std::array<float, 4> sum{};
      bool hasNothing = false;
      const auto each = [&](auto what) {
        for (size_t y = 0; y < 16; ++y)
          for (size_t x = 0; x < 16; ++x)
            what(y * across + static_cast<size_t>(column) * 16 + x);
      };
      each([&](size_t i) {
        const float a = planes[3][i];
        hasNothing |= a <= 0.0f;
        for (size_t p = 0; p < 4; ++p)
          sum[p] += a > 0.0f ? planes[p][i] : 0.0f;
        const float scale = a > 0.0f ? 1.0f / a : 0.0f;
        for (size_t p = 0; p < 3; ++p)
          planes[p][i] = std::min(planes[p][i] * scale, 1.0f);
      });
      if (!hasNothing || sum[3] <= 0.0f)
        continue;
      each([&](size_t i) {
        if (planes[3][i] <= 0.0f)
          for (size_t p = 0; p < 3; ++p)
            planes[p][i] = std::min(sum[p] / sum[3], 1.0f);
      });
    }
  }

  // 0 is the middle of the range, whose ends are -256 and 256: black is at 16
  // of 256 and white at 235.
  const size_t count = across * 16;
  for (size_t i = 0; i < count; ++i) {
    const float r = planes[0][i], g = planes[1][i], b = planes[2][i];
    const float bright = kr * r + kg * g + kb * b;
    planes[0][i] = bright * 438.0f - 224.0f;
    planes[1][i] = (b - bright) * toBlue * 448.0f;
    planes[2][i] = (r - bright) * toRed * 448.0f;
  }
  if (_chromaBlocks == 2) {
    // Half as many across, each at the place of the left one of two.
    for (size_t p = 1; p < 3; ++p)
      for (size_t y = 0; y < 16; ++y) {
        float *line = planes[p] + y * across;
        float left = line[0];
        for (size_t x = 0; x < across; x += 2) {
          const float here = line[x], right = line[x + 1];
          line[x / 2] = left * 0.25f + here * 0.5f + right * 0.25f;
          left = right;
        }
      }
  }

  for (const Slice &slice : _slices) {
    auto *out = const_cast<int16_t *>(coefficients(row, slice));
    const int bright = 4 * slice.count, coloured = _chromaBlocks * slice.count;
    for (int m = 0; m < slice.count; ++m) {
      const auto x = static_cast<size_t>(slice.first + m) * 16;
      for (int i = 0; i < 4; ++i)
        transformBlock(planes[0] + x + static_cast<size_t>(i % 2) * 8 +
                           static_cast<size_t>(i / 2) * 8 * across,
                       across, out, bright, m * 4 + i);
      for (int p = 1; p < 3; ++p)
        for (int i = 0; i < _chromaBlocks; ++i)
          // Down first, unlike the brightness.
          transformBlock(planes[p] + (_chromaBlocks == 2 ? x / 2 : x) +
                             static_cast<size_t>(i / 2) * 8 +
                             static_cast<size_t>(i % 2) * 8 * across,
                         across, out + (bright + (p - 1) * coloured) * kBlock,
                         coloured, m * _chromaBlocks + i);
    }
  }
}

const int16_t *PhProResEncoder::coefficients(int row,
                                             const Slice &slice) const {
  const auto before = static_cast<size_t>(row) * static_cast<size_t>(_columns) +
                      static_cast<size_t>(slice.first);
  return _coefficients.data() +
         before * static_cast<size_t>((4 + 2 * _chromaBlocks) * kBlock);
}

// How long the picture's colours would be, judged by some of the slices.
uint64_t PhProResEncoder::bits(int quantizer) {
  const int count = static_cast<int>(_slices.size());
  const int every = count * _rows >= 1024 ? 8 : 1;
  eachRow([&](int row) {
    uint64_t length = 0;
    int judged = 0;
    for (int i = 0; i < count; ++i) {
      if ((i * 3 + row) % every != 0)
        continue;
      const Slice &slice = _slices[static_cast<size_t>(i)];
      const int bright = 4 * slice.count;
      const int coloured = _chromaBlocks * slice.count;
      std::array<int16_t, kSlice * 12 * kBlock> values;
      quantize(coefficients(row, slice), values.data(),
               (bright + 2 * coloured) * kBlock, quantizer);
      Counter counter;
      putCoefficients(counter, values.data(), bright);
      putCoefficients(counter, values.data() + bright * kBlock, coloured);
      putCoefficients(counter, values.data() + (bright + coloured) * kBlock,
                      coloured);
      length += counter.bits();
      judged += slice.count;
    }
    _rowBits[static_cast<size_t>(row)] =
        judged > 0 ? length * static_cast<uint64_t>(_columns) /
                         static_cast<uint64_t>(judged)
                   : 0;
  });
  return std::accumulate(_rowBits.begin(), _rowBits.end(), uint64_t{0});
}

int PhProResEncoder::finestWithin(uint64_t budget) {
  uint64_t length = bits(1);
  if (length <= budget)
    return 1;
  int tooFine = 1, coarse = kCoarsest, at = 1;
  while (coarse - tooFine > 1) {
    // Twice as coarse is about half as long.
    const double guess = static_cast<double>(scaleOf(at)) *
                         static_cast<double>(length) /
                         static_cast<double>(std::max<uint64_t>(budget, 1));
    const double index = guess <= 128.0 ? guess : 128.0 + (guess - 128.0) / 4.0;
    at = static_cast<int>(std::clamp(std::ceil(index), tooFine + 1.0,
                                     std::max(coarse - 1.0, tooFine + 1.0)));
    length = bits(at);
    if (length > budget) {
      tooFine = at;
      continue;
    }
    coarse = at;
    if (length > budget - budget / 16)
      break;
  }
  return coarse;
}

void PhProResEncoder::writeRow(int row, int quantizer) {
  Row &coded = _coded[static_cast<size_t>(row)];
  const Row &alpha = _alpha[static_cast<size_t>(row)];
  coded.bytes.clear();
  coded.sizes.clear();
  size_t alphaAt = 0;
  for (size_t i = 0; i < _slices.size(); ++i) {
    const Slice &slice = _slices[i];
    const int blocks[3] = {4 * slice.count, _chromaBlocks * slice.count,
                           _chromaBlocks * slice.count};
    std::array<int16_t, kSlice * 12 * kBlock> values;
    quantize(coefficients(row, slice), values.data(),
             (blocks[0] + blocks[1] + blocks[2]) * kBlock, quantizer);

    const size_t start = coded.bytes.size();
    const size_t header = _format.alpha ? 8 : 6;
    coded.bytes.resize(start + header);
    const int16_t *in = values.data();
    size_t lengths[3];
    for (size_t p = 0; p < 3; ++p) {
      const size_t before = coded.bytes.size();
      Writer writer(coded.bytes);
      putCoefficients(writer, in, blocks[p]);
      writer.align();
      lengths[p] = coded.bytes.size() - before;
      in += blocks[p] * kBlock;
    }
    uint8_t *head = coded.bytes.data() + start;
    head[0] = static_cast<uint8_t>(header << 3);
    head[1] = static_cast<uint8_t>(quantizer);
    setBig(head + 2, static_cast<uint16_t>(lengths[0]));
    setBig(head + 4, static_cast<uint16_t>(lengths[1]));
    if (_format.alpha) {
      setBig(head + 6, static_cast<uint16_t>(lengths[2]));
      const auto from = alpha.bytes.begin() + static_cast<ptrdiff_t>(alphaAt);
      coded.bytes.insert(coded.bytes.end(), from,
                         from + static_cast<ptrdiff_t>(alpha.sizes[i]));
      alphaAt += alpha.sizes[i];
    }
    coded.sizes.push_back(static_cast<uint32_t>(coded.bytes.size() - start));
  }
}

void PhProResEncoder::writeFrame() {
  constexpr uint16_t kHeader = 148;
  _frame.clear();
  putBig<uint32_t>(_frame, 0); // the length, at the end
  for (const char c : {'i', 'c', 'p', 'f'})
    _frame.push_back(static_cast<uint8_t>(c));
  putBig<uint16_t>(_frame, kHeader);
  putBig<uint16_t>(_frame, _format.alpha ? 1 : 0); // the version
  for (const char c : {'p', 'h', 's', 't'})
    _frame.push_back(static_cast<uint8_t>(c));
  putBig(_frame, static_cast<uint16_t>(_format.width));
  putBig(_frame, static_cast<uint16_t>(_format.height));
  _frame.push_back(static_cast<uint8_t>((_format.alpha ? 3 : 2) << 6));
  _frame.push_back(
      static_cast<uint8_t>(1 << 4 | frameRateCode(_format.frameRate)));
  const PhMovieColorCodes codes = phMovieColorCodes(_format.color);
  for (const int code : {codes.primaries, codes.transfer, codes.matrix})
    _frame.push_back(static_cast<uint8_t>(code));
  _frame.push_back(_format.alpha ? 2 : 0);
  _frame.push_back(0);
  // Both matrices, which not every reader does without.
  _frame.push_back(3);
  _frame.insert(_frame.end(), 2 * kBlock, uint8_t{kWeight});

  const size_t picture = _frame.size();
  const size_t slices = _slices.size() * _coded.size();
  _frame.push_back(8 << 3);
  putBig<uint32_t>(_frame, 0); // the length, at the end
  putBig(_frame, static_cast<uint16_t>(slices <= 0xffff ? slices : 0));
  _frame.push_back(kSliceShift << 4);
  for (const Row &row : _coded)
    for (const uint32_t size : row.sizes)
      putBig(_frame, static_cast<uint16_t>(size));
  for (const Row &row : _coded)
    _frame.insert(_frame.end(), row.bytes.begin(), row.bytes.end());
  setBig(_frame.data() + picture + 1,
         static_cast<uint32_t>(_frame.size() - picture));
  setBig(_frame.data(), static_cast<uint32_t>(_frame.size()));
}
