#pragma once

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

// What goes between the machines of a show (PhShowGroup), in bytes: numbers low
// byte first, texts after their length.
class PhShowWriter {
public:
  static constexpr size_t kLongestName = 96;

  explicit PhShowWriter(std::string_view begins = {}) : _bytes(begins) {}

  template <typename T> PhShowWriter &number(T value) {
    if constexpr (std::is_same_v<T, float>)
      number(std::bit_cast<uint32_t>(value));
    else if constexpr (std::is_same_v<T, double>)
      number(std::bit_cast<uint64_t>(value));
    else {
      auto bits = static_cast<uint64_t>(value);
      for (size_t i = 0; i < sizeof(T); ++i, bits >>= 8)
        _bytes += static_cast<char>(bits & 0xFF);
    }
    return *this;
  }
  // As it is. One longer than Length counts to is not to be given.
  template <typename Length = uint16_t>
  PhShowWriter &text(std::string_view text) {
    number(static_cast<Length>(text.size()));
    _bytes += text;
    return *this;
  }
  // One for a person to read, cut short where it is very long.
  PhShowWriter &name(std::string_view name) {
    // Not in the middle of a character.
    size_t size = std::min(name.size(), kLongestName);
    while (size < name.size() && size > 0 &&
           (static_cast<unsigned char>(name[size]) & 0xC0) == 0x80)
      --size;
    return text<uint8_t>(name.substr(0, size));
  }

  const std::string &bytes() const { return _bytes; }
  size_t size() const { return _bytes.size(); }
  std::string take() { return std::move(_bytes); }

private:
  std::string _bytes;
};

// Whatever is asked for beyond the end is nothing, and isWhole() says so.
class PhShowReader {
public:
  explicit PhShowReader(std::string_view bytes) : _rest(bytes) {}

  template <typename T> T number() {
    if constexpr (std::is_same_v<T, float>)
      return std::bit_cast<float>(number<uint32_t>());
    else if constexpr (std::is_same_v<T, double>)
      return std::bit_cast<double>(number<uint64_t>());
    else {
      if (_rest.size() < sizeof(T)) {
        _isWhole = false;
        _rest = {};
        return T{};
      }
      uint64_t bits = 0;
      for (size_t i = 0; i < sizeof(T); ++i)
        bits |= static_cast<uint64_t>(static_cast<unsigned char>(_rest[i]))
                << (8 * i);
      _rest.remove_prefix(sizeof(T));
      return static_cast<T>(bits);
    }
  }
  template <typename Length = uint16_t> std::string text() {
    const size_t size = number<Length>();
    if (_rest.size() < size) {
      _isWhole = false;
      return {};
    }
    std::string text(_rest.substr(0, size));
    _rest.remove_prefix(size);
    return text;
  }
  std::string name() { return text<uint8_t>(); }

  bool isWhole() const { return _isWhole; }

private:
  std::string_view _rest;
  bool _isWhole = true;
};
