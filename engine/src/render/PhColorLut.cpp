#include "render/PhColorLut.hpp"

#include "core/PhImage.hpp"
#include "core/PhString.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {

uint16_t floatToHalf(float value) {
  uint32_t bits = 0;
  std::memcpy(&bits, &value, sizeof(bits));
  const uint32_t sign = (bits >> 16) & 0x8000u;
  const uint32_t rawExponent = (bits >> 23) & 0xffu;
  uint32_t mantissa = bits & 0x7fffffu;
  if (rawExponent == 0xffu)
    return static_cast<uint16_t>(sign | (mantissa ? 0x7e00u : 0x7c00u));

  const int exponent = static_cast<int>(rawExponent) - 127 + 15;
  if (exponent >= 31)
    return static_cast<uint16_t>(sign | 0x7c00u);
  if (exponent <= 0) {
    if (exponent < -10)
      return static_cast<uint16_t>(sign);
    mantissa |= 0x800000u;
    const int shift = 14 - exponent;
    uint32_t half = mantissa >> shift;
    if ((mantissa >> (shift - 1)) & 1u)
      ++half;
    return static_cast<uint16_t>(sign | half);
  }
  // A carry out of the mantissa lands in the exponent, which is the next
  // value up -- so rounding needs no case of its own.
  uint32_t half = (static_cast<uint32_t>(exponent) << 10) | (mantissa >> 13);
  if (mantissa & 0x1000u)
    ++half;
  return static_cast<uint16_t>(sign | half);
}

void fail(std::string *error, std::string message) {
  if (error)
    *error = std::move(message);
}

std::vector<std::string_view> tokens(std::string_view line) {
  std::vector<std::string_view> out;
  size_t at = 0;
  while (at < line.size()) {
    const size_t start = line.find_first_not_of(PhString::kWhitespace, at);
    if (start == std::string_view::npos)
      break;
    size_t end = line.find_first_of(PhString::kWhitespace, start);
    if (end == std::string_view::npos)
      end = line.size();
    out.push_back(line.substr(start, end - start));
    at = end;
  }
  return out;
}

// A whole token as a number. A plus sign in front is legal in the files and
// not in parseDouble.
bool number(std::string_view token, float &out) {
  if (!token.empty() && token.front() == '+')
    token.remove_prefix(1);
  double value = 0.0;
  if (token.empty() || PhString::parseDouble(token, value) != token.size())
    return false;
  out = static_cast<float>(value);
  return true;
}

bool triple(const std::vector<std::string_view> &parts, size_t first,
            float out[3]) {
  if (parts.size() != first + 3)
    return false;
  return number(parts[first], out[0]) && number(parts[first + 1], out[1]) &&
         number(parts[first + 2], out[2]);
}

} // namespace

PhColorLut PhColorLut::identity(int size) {
  PhColorLut lut;
  size = std::clamp(size, 2, MaxSize);
  lut._size = size;
  lut._data.resize(static_cast<size_t>(size) * size * size * 3);
  const float step = 1.0f / static_cast<float>(size - 1);
  for (int b = 0; b < size; ++b)
    for (int g = 0; g < size; ++g)
      for (int r = 0; r < size; ++r)
        lut.setEntry(r, g, b, PhColor(r * step, g * step, b * step, 1.0f));
  return lut;
}

std::string PhColorLut::toCube() const {
  std::string out;
  if (!isValid())
    return out;
  out.reserve(static_cast<size_t>(_size) * _size * _size * 28 + 64);
  if (!_title.empty())
    out += "TITLE \"" + _title + "\"\n";
  out += "LUT_3D_SIZE " + std::to_string(_size) + "\n";
  char row[64];
  for (size_t i = 0; i + 2 < _data.size(); i += 3) {
    std::snprintf(row, sizeof(row), "%.6f %.6f %.6f\n", _data[i], _data[i + 1],
                  _data[i + 2]);
    out += row;
  }
  return out;
}

PhColor PhColorLut::entry(int r, int g, int b) const {
  if (!isValid())
    return {};
  r = std::clamp(r, 0, _size - 1);
  g = std::clamp(g, 0, _size - 1);
  b = std::clamp(b, 0, _size - 1);
  const size_t at = (static_cast<size_t>(b) * _size * _size +
                     static_cast<size_t>(g) * _size + r) *
                    3;
  return PhColor(_data[at], _data[at + 1], _data[at + 2], 1.0f);
}

void PhColorLut::setEntry(int r, int g, int b, const PhColor &color) {
  if (!isValid() || r < 0 || g < 0 || b < 0 || r >= _size || g >= _size ||
      b >= _size)
    return;
  const size_t at = (static_cast<size_t>(b) * _size * _size +
                     static_cast<size_t>(g) * _size + r) *
                    3;
  _data[at] = color.r;
  _data[at + 1] = color.g;
  _data[at + 2] = color.b;
}

PhColor PhColorLut::sample(const PhColor &color) const {
  if (!isValid())
    return color;
  const float last = static_cast<float>(_size - 1);
  const float in[3] = {std::clamp(color.r, 0.0f, 1.0f) * last,
                       std::clamp(color.g, 0.0f, 1.0f) * last,
                       std::clamp(color.b, 0.0f, 1.0f) * last};
  int low[3];
  float t[3];
  for (int i = 0; i < 3; ++i) {
    low[i] = std::min(static_cast<int>(in[i]), _size - 2);
    t[i] = in[i] - static_cast<float>(low[i]);
  }

  float out[3] = {0.0f, 0.0f, 0.0f};
  for (int corner = 0; corner < 8; ++corner) {
    const int dr = corner & 1;
    const int dg = (corner >> 1) & 1;
    const int db = (corner >> 2) & 1;
    const float weight = (dr ? t[0] : 1.0f - t[0]) * (dg ? t[1] : 1.0f - t[1]) *
                         (db ? t[2] : 1.0f - t[2]);
    const PhColor value = entry(low[0] + dr, low[1] + dg, low[2] + db);
    out[0] += value.r * weight;
    out[1] += value.g * weight;
    out[2] += value.b * weight;
  }
  return PhColor(out[0], out[1], out[2], color.a);
}

PhColorLut::Layout PhColorLut::layout() const {
  Layout layout;
  if (!isValid())
    return layout;
  layout.size = _size;
  layout.columns =
      static_cast<int>(std::ceil(std::sqrt(static_cast<double>(_size))));
  layout.rows = (_size + layout.columns - 1) / layout.columns;
  return layout;
}

std::shared_ptr<PhImage> PhColorLut::toImage() const {
  if (!isValid())
    return nullptr;
  const Layout grid = layout();
  auto image = std::make_shared<PhImage>(grid.width(), grid.height(),
                                         PhPixelFormat::RGBA16F);
  if (!image->isValid())
    return nullptr;

  // Tiles past the last blue step stay black: nothing addresses them.
  std::vector<uint16_t> texels(
      static_cast<size_t>(grid.width()) * grid.height() * 4, 0);
  const uint16_t one = floatToHalf(1.0f);
  for (int b = 0; b < _size; ++b) {
    const int tileX = (b % grid.columns) * _size;
    const int tileY = (b / grid.columns) * _size;
    for (int g = 0; g < _size; ++g) {
      for (int r = 0; r < _size; ++r) {
        const PhColor value = entry(r, g, b);
        const size_t at =
            (static_cast<size_t>(tileY + g) * grid.width() + tileX + r) * 4;
        texels[at] = floatToHalf(value.r);
        texels[at + 1] = floatToHalf(value.g);
        texels[at + 2] = floatToHalf(value.b);
        texels[at + 3] = one;
      }
    }
  }
  std::memcpy(image->data(), texels.data(),
              std::min(image->totalBytes(), texels.size() * sizeof(uint16_t)));
  return image;
}

bool PhColorLut::parseCube(std::string_view text, PhColorLut &out,
                           std::string *error) {
  PhColorLut lut;
  float domainMin[3] = {0.0f, 0.0f, 0.0f};
  float domainMax[3] = {1.0f, 1.0f, 1.0f};
  std::vector<float> values;

  for (std::string_view raw : PhString::split(text, '\n')) {
    const std::string_view line = PhString::trim(raw);
    if (line.empty() || line.front() == '#')
      continue;

    const auto parts = tokens(line);
    const std::string_view head = parts.front();
    const bool keyword =
        std::isalpha(static_cast<unsigned char>(head.front())) != 0;
    if (!keyword) {
      float rgb[3];
      if (!triple(parts, 0, rgb)) {
        fail(error, "a table row is not three numbers: " + std::string(line));
        return false;
      }
      values.insert(values.end(), rgb, rgb + 3);
      continue;
    }

    if (head == "TITLE") {
      std::string_view title = PhString::trim(line.substr(head.size()));
      if (title.size() >= 2 && title.front() == '"' && title.back() == '"')
        title = title.substr(1, title.size() - 2);
      lut._title = std::string(title);
    } else if (head == "LUT_3D_SIZE") {
      float size = 0.0f;
      if (parts.size() != 2 || !number(parts[1], size) || size < 2.0f ||
          size > static_cast<float>(MaxSize) || size != std::floor(size)) {
        fail(error, "LUT_3D_SIZE has to be a whole number from 2 to " +
                        std::to_string(MaxSize));
        return false;
      }
      lut._size = static_cast<int>(size);
    } else if (head == "LUT_1D_SIZE") {
      fail(error, "a 1D table; only 3D tables are read");
      return false;
    } else if (head == "DOMAIN_MIN") {
      if (!triple(parts, 1, domainMin)) {
        fail(error, "DOMAIN_MIN is not three numbers");
        return false;
      }
    } else if (head == "DOMAIN_MAX") {
      if (!triple(parts, 1, domainMax)) {
        fail(error, "DOMAIN_MAX is not three numbers");
        return false;
      }
    } else if (head == "LUT_3D_INPUT_RANGE") {
      // Resolve's spelling of the same thing, one range for all channels.
      float low = 0.0f;
      float high = 1.0f;
      if (parts.size() != 3 || !number(parts[1], low) ||
          !number(parts[2], high)) {
        fail(error, "LUT_3D_INPUT_RANGE is not two numbers");
        return false;
      }
      std::fill(domainMin, domainMin + 3, low);
      std::fill(domainMax, domainMax + 3, high);
    }
    // Any other keyword belongs to a tool this is not; the table is still a
    // table without it.
  }

  if (lut._size < 2) {
    fail(error, "no LUT_3D_SIZE");
    return false;
  }
  const size_t expected =
      static_cast<size_t>(lut._size) * lut._size * lut._size * 3;
  if (values.size() != expected) {
    fail(error, "expected " + std::to_string(expected / 3) + " rows for size " +
                    std::to_string(lut._size) + ", found " +
                    std::to_string(values.size() / 3));
    return false;
  }
  lut._data = std::move(values);

  bool unitDomain = true;
  for (int i = 0; i < 3; ++i) {
    if (!(domainMax[i] > domainMin[i])) {
      fail(error, "DOMAIN_MAX has to be above DOMAIN_MIN");
      return false;
    }
    unitDomain = unitDomain && domainMin[i] == 0.0f && domainMax[i] == 1.0f;
  }
  if (!unitDomain) {
    // Entry i of the result answers for input i / (size - 1); where that falls
    // in the authored table depends on the range it was declared over.
    PhColorLut resampled = lut;
    const float step = 1.0f / static_cast<float>(lut._size - 1);
    for (int b = 0; b < lut._size; ++b)
      for (int g = 0; g < lut._size; ++g)
        for (int r = 0; r < lut._size; ++r) {
          const PhColor at(
              (r * step - domainMin[0]) / (domainMax[0] - domainMin[0]),
              (g * step - domainMin[1]) / (domainMax[1] - domainMin[1]),
              (b * step - domainMin[2]) / (domainMax[2] - domainMin[2]), 1.0f);
          resampled.setEntry(r, g, b, lut.sample(at));
        }
    lut = std::move(resampled);
  }

  out = std::move(lut);
  return true;
}
