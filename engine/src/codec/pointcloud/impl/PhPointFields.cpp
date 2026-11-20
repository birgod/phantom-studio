#include "codec/pointcloud/impl/PhPointFields.hpp"

#include "core/PhString.hpp"
#include "os/PhFile.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace PhPointFields {

namespace {

template <typename T> T load(const uint8_t *p, bool swap) {
  uint8_t bytes[sizeof(T)];
  std::memcpy(bytes, p, sizeof(T));
  if (swap)
    std::reverse(bytes, bytes + sizeof(T));
  T value;
  std::memcpy(&value, bytes, sizeof(T));
  return value;
}

bool isWhitespace(char c) {
  return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' ||
         c == '\v';
}

} // namespace

uint32_t sizeOf(Scalar type) {
  switch (type) {
  case Scalar::Int8:
  case Scalar::UInt8:
    return 1;
  case Scalar::Int16:
  case Scalar::UInt16:
    return 2;
  case Scalar::Int32:
  case Scalar::UInt32:
  case Scalar::Float32:
    return 4;
  case Scalar::Float64:
    return 8;
  }
  return 0;
}

Layout layoutOf(const std::vector<Field> &fields) {
  Layout layout;
  for (int i = 0; i < static_cast<int>(fields.size()); ++i) {
    const std::string name = PhString::toLower(fields[i].name);
    auto is = [&](std::initializer_list<std::string_view> names) {
      return std::ranges::find(names, name) != names.end();
    };
    if (name == "x")
      layout.x = i;
    else if (name == "y")
      layout.y = i;
    else if (name == "z")
      layout.z = i;
    else if (name == "rgb" || name == "rgba") {
      layout.packedColor = i;
      layout.packedHasAlpha = name == "rgba";
    } else if (is({"red", "r", "diffuse_red"}))
      layout.red = i;
    else if (is({"green", "g", "diffuse_green"}))
      layout.green = i;
    else if (is({"blue", "b", "diffuse_blue"}))
      layout.blue = i;
    else if (is({"alpha", "a", "diffuse_alpha"}))
      layout.alpha = i;
    else if (is({"intensity", "scalar_intensity", "reflectivity",
                 "reflectance"}))
      layout.intensity = i;
  }
  return layout;
}

double read(const uint8_t *p, Scalar type, bool swap) {
  switch (type) {
  case Scalar::Int8:
    return static_cast<int8_t>(*p);
  case Scalar::UInt8:
    return *p;
  case Scalar::Int16:
    return load<int16_t>(p, swap);
  case Scalar::UInt16:
    return load<uint16_t>(p, swap);
  case Scalar::Int32:
    return load<int32_t>(p, swap);
  case Scalar::UInt32:
    return load<uint32_t>(p, swap);
  case Scalar::Float32:
    return load<float>(p, swap);
  case Scalar::Float64:
    return load<double>(p, swap);
  }
  return 0.0;
}

uint32_t readBits(const uint8_t *p, Scalar type, bool swap) {
  if (sizeOf(type) == 4)
    return load<uint32_t>(p, swap);
  return static_cast<uint32_t>(read(p, type, swap));
}

uint32_t textBits(double value, Scalar type) {
  const bool wholeNumber =
      value >= 1.0 && value <= 4294967295.0 && value == std::floor(value);
  if (type == Scalar::Float32 && !wholeNumber)
    return std::bit_cast<uint32_t>(static_cast<float>(value));
  return static_cast<uint32_t>(value);
}

uint8_t channel(double value, Scalar type) {
  switch (type) {
  case Scalar::Float32:
  case Scalar::Float64:
    value *= 255.0;
    break;
  case Scalar::Int16:
  case Scalar::UInt16:
    value /= 257.0;
    break;
  default:
    break;
  }
  return static_cast<uint8_t>(std::clamp(value + 0.5, 0.0, 255.0));
}

Builder::Builder(size_t expected)
    : _data(expected * sizeof(PhPointCloud::PackedPoint)) {}

void Builder::push(const PhPointCloud::PackedPoint &point) {
  const size_t at = static_cast<size_t>(_count) * sizeof(point);
  if (at + sizeof(point) > _data.size())
    _data.resize(std::max(at + sizeof(point), _data.size() * 2));
  std::memcpy(_data.data() + at, &point, sizeof(point));
  ++_count;
}

PhPointCloud Builder::finish() {
  PhPointCloud cloud;
  cloud.setPackedPoints(std::move(_data), _count);
  return cloud;
}

bool Words::next(std::string_view &word) {
  while (_at < _text.size() && isWhitespace(_text[_at]))
    ++_at;
  if (_at >= _text.size())
    return false;
  const size_t start = _at;
  while (_at < _text.size() && !isWhitespace(_text[_at]))
    ++_at;
  word = _text.substr(start, _at - start);
  return true;
}

bool Words::nextNumber(double &value) {
  std::string_view word;
  if (!next(word))
    return false;
  // A leading plus is valid in these files but not to parseDouble.
  if (word.size() > 1 && word.front() == '+')
    word.remove_prefix(1);
  return PhString::parseDouble(word, value) == word.size();
}

std::vector<uint8_t> readFile(const std::string &path, std::string &error) {
  PhFile file(path);
  if (!file.open(PhFile::ReadOnly)) {
    error = "Cannot open " + path + ": " + file.errorString();
    return {};
  }
  return file.readAllBytes();
}

} // namespace PhPointFields
