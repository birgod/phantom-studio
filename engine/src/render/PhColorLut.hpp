#pragma once

#include "core/PhColor.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

class PhImage;

// What a table is looked up by, and so what its entries are spread over.
enum class PhColorLutInput : uint8_t {
  // A picture's signal, 0..1.
  Signal,
  // Linear light (1.0 = reference white), by its PQ code: entries stand as
  // close together in the shadows as in the highlights to the eye, up to PQ's
  // 10000 cd/m2. Spread evenly over light, nearly all of a table would go to
  // highlights and what is dark would fall between its first two entries.
  Pq,
};

// A 3D colour lookup table: size^3 output colours, indexed by an input colour
// whose channels each run 0..1 across the table.
//
// The data, with no file and no GPU in it -- the same split as PhImage and the
// texture that shows one.
class PH_API PhColorLut {
public:
  // What a shader can address: the tiles of the largest table still fit a 4096
  // texture (see layout()).
  static constexpr int MaxSize = 256;

  PhColorLut() = default;

  // The table that changes nothing.
  static PhColorLut identity(int size);

  // Reads an Adobe / Resolve `.cube`. Only 3D tables; a 1D one is a different
  // shape and is refused, as is anything malformed, with the reason in `error`.
  // A table declared over an input range other than 0..1 is resampled onto
  // 0..1 here, so nothing downstream has a domain to remember.
  static bool parseCube(std::string_view text, PhColorLut &out,
                        std::string *error = nullptr);

  // The table as a `.cube` that parseCube reads back to the same entries. What
  // it is looked up by has no place in the file: for tables over a signal.
  std::string toCube() const;

  bool isValid() const { return _size >= 2; }
  int size() const { return _size; }
  const std::string &title() const { return _title; }
  void setTitle(std::string title) { _title = std::move(title); }
  PhColorLutInput input() const { return _input; }
  void setInput(PhColorLutInput input) { _input = input; }

  // The channel value the entry at `index` answers for.
  float inputAt(int index) const;

  // The entry at integer coordinates. Red varies fastest in storage, as in the
  // file.
  PhColor entry(int r, int g, int b) const;
  void setEntry(int r, int g, int b, const PhColor &color);

  // Trilinear lookup of a straight colour, by input(); alpha passes through.
  // The CPU form of phColorLutTaps in shader/coloradjust.hlsli.
  PhColor sample(const PhColor &color) const;

  // How the table is laid out as a 2D image: one size x size tile per blue
  // step, red across a tile and green down it, tiles in rows of `columns`.
  //
  // 2D rather than a volume texture because the upload path, like everything
  // else that shows a picture here, is 2D -- and a grid rather than one strip
  // so a 65^3 table fits a device whose textures stop at 4096.
  struct Layout {
    int size = 0;
    int columns = 0;
    int rows = 0;
    int width() const { return columns * size; }
    int height() const { return rows * size; }
  };
  Layout layout() const;

  // The table as an RGBA16F image in that layout. Half float, since a table is
  // authored in float and 8 bits of it band in the shadows.
  std::shared_ptr<PhImage> toImage() const;

private:
  int _size = 0;
  PhColorLutInput _input = PhColorLutInput::Signal;
  std::string _title;
  std::vector<float> _data; // rgb triples, size^3 of them
};
