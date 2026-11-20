#pragma once

#include "core/PhPointCloud.hpp"

#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// What PLY and PCD share: a point is a record of named scalar fields, and
// which of those make a position, a colour and an intensity is decided by
// name the same way for both.
namespace PhPointFields {

enum class Scalar : uint8_t {
  Int8,
  UInt8,
  Int16,
  UInt16,
  Int32,
  UInt32,
  Float32,
  Float64,
};

uint32_t sizeOf(Scalar type);

struct Field {
  std::string name;
  Scalar type = Scalar::Float32;
  // Bytes from the start of a record; unused for text.
  uint32_t offset = 0;
};

// Which fields make a point (-1: absent).
struct Layout {
  int x = -1, y = -1, z = -1;
  // PCL's "rgb" / "rgba": 0xAARRGGBB in 32 bits, often stored as a float.
  int packedColor = -1;
  bool packedHasAlpha = false;
  int red = -1, green = -1, blue = -1, alpha = -1;
  int intensity = -1;

  bool hasPosition() const { return x >= 0 && y >= 0 && z >= 0; }
};

Layout layoutOf(const std::vector<Field> &fields);

// One value at `p`, byte-swapped first when `swap`.
double read(const uint8_t *p, Scalar type, bool swap);
// The value's own bits, for a packed colour stored as a float.
uint32_t readBits(const uint8_t *p, Scalar type, bool swap);

// The bits of a packed colour written as text. PCL writes an "rgb" field typed
// float as the integer it packs; a colour that really is a float's bits is
// never a whole number of 1 or more, so such a number is the integer.
uint32_t textBits(double value, Scalar type);

// A colour channel as a byte: integers are taken as 0..255 (16 bits scaled
// down), floating point as 0..1.
uint8_t channel(double value, Scalar type);

// Points as they are read, packed for the GPU. A point whose position is not
// finite is not kept (PCD marks a missing reading with NaN).
class Builder {
public:
  explicit Builder(size_t expected);
  // `value(i)` gives field i as a double, `bits(i)` its bits.
  template <typename Value, typename Bits>
  void add(const std::vector<Field> &fields, const Layout &layout,
           Value &&value, Bits &&bits);
  PhPointCloud finish();

private:
  PhByteArray _data;
  uint32_t _count = 0;
  void push(const PhPointCloud::PackedPoint &point);
};

template <typename Value, typename Bits>
void Builder::add(const std::vector<Field> &fields, const Layout &layout,
                  Value &&value, Bits &&bits) {
  const auto x = static_cast<float>(value(layout.x));
  const auto y = static_cast<float>(value(layout.y));
  const auto z = static_cast<float>(value(layout.z));
  if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
    return;
  PhPointCloud::PackedPoint point;
  point.position = PhVector3f(x, y, z);
  if (layout.packedColor >= 0) {
    const uint32_t packed = bits(layout.packedColor);
    point.color[0] = static_cast<uint8_t>(packed >> 16);
    point.color[1] = static_cast<uint8_t>(packed >> 8);
    point.color[2] = static_cast<uint8_t>(packed);
    point.color[3] =
        layout.packedHasAlpha ? static_cast<uint8_t>(packed >> 24) : 255;
  } else if (layout.red >= 0 && layout.green >= 0 && layout.blue >= 0) {
    point.color[0] = channel(value(layout.red), fields[layout.red].type);
    point.color[1] = channel(value(layout.green), fields[layout.green].type);
    point.color[2] = channel(value(layout.blue), fields[layout.blue].type);
    if (layout.alpha >= 0)
      point.color[3] = channel(value(layout.alpha), fields[layout.alpha].type);
  }
  if (layout.intensity >= 0)
    point.intensity = static_cast<float>(value(layout.intensity));
  push(point);
}

// Whitespace-separated words of a text body, one after another.
class Words {
public:
  explicit Words(std::string_view text) : _text(text) {}
  bool next(std::string_view &word);
  bool nextNumber(double &value);

private:
  std::string_view _text;
  size_t _at = 0;
};

// The bytes of a file, or empty with `error` set.
std::vector<uint8_t> readFile(const std::string &path, std::string &error);

} // namespace PhPointFields
