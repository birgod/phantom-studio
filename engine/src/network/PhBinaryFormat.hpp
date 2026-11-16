#pragma once

#include "reflection/PhApi.hpp"

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

// A binary message laid out by a line of text, the way Python's struct module
// writes one, with the values named in place:
//
//   <i{count} [f{x} f{z} f{radius} i{zone}]
//
// is a little-endian int32 of how many there are, then for each of them three
// float32s and an int32. What a receiver made for some other program expects
// is written down once, here, rather than in a sender of its own.
//
//   < > ! =      byte order from here on: little, big, network (big), this
//                machine's. Little to begin with.
//   b B h H      int8 uint8 int16 uint16
//   i I q Q      int32 uint32 int64 uint64
//   f d          float32 float64
//   ?            a byte, 0 or 1
//   x 4x         zero bytes, one or as many as said
//   s s16        text as its bytes; with a length, cut or filled with zeros to
//                it
//   [ ... ]      once for each row (of the objects, or of a table), in turn
//
// Each type but x takes a value straight after it: {name}, a number (12, -3.5,
// 0x7E), or "text". A number goes into an integer rounded and held to what it
// can hold.
using PhBinaryValue = std::variant<double, std::string>;

class PH_API PhBinaryFormat {
public:
  // The values a format names. `value` answers for a name outside [ ];
  // `rowValue` for one inside, for the row it is at. Nothing for a name it does
  // not know.
  struct Source {
    std::function<std::optional<PhBinaryValue>(std::string_view name)> value;
    size_t rows = 0;
    std::function<std::optional<PhBinaryValue>(size_t row,
                                               std::string_view name)>
        rowValue;
  };

  PhBinaryFormat();
  ~PhBinaryFormat();
  PhBinaryFormat(PhBinaryFormat &&) noexcept;
  PhBinaryFormat &operator=(PhBinaryFormat &&) noexcept;

  // False, and why in `error`, for what is not a format.
  bool parse(std::string_view text, std::string *error = nullptr);
  // The bytes, or false and why: a name nothing answers, a number for text.
  bool pack(const Source &source, std::string &out,
            std::string *error = nullptr) const;
  // How many bytes it writes for `rows` rows, when no text is in it at its own
  // length; nothing otherwise.
  std::optional<size_t> size(size_t rows) const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
