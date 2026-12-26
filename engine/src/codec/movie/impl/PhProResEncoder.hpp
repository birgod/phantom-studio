#pragma once

#include "codec/movie/PhMovieCodec.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <vector>

// Pictures as ProRes (SMPTE RDD 36), each on its own: 4:4:4 with 16 bits of
// alpha where the format is see-through, 4:2:2 at the rate of "HQ" without.
//
// The quantiser is one for a whole picture: the finest that keeps it within
// its share of the bitrate. It follows from the picture alone, so that a part
// of a movie is written as it is within the whole. The alpha loses nothing and
// comes on top.
class PH_API PhProResEncoder {
public:
  explicit PhProResEncoder(const PhMovieFormat &format);

  // The signal as four half floats a pixel, tightly packed, the colour scaled
  // by the alpha. The frame as a file holds it, until the next.
  const std::vector<uint8_t> &encode(const uint16_t *pixels);

  // Of the last frame: 1 is the finest there is.
  int quantizer() const { return _quantizer; }

private:
  // Macroblocks side by side, the same in every row of them.
  struct Slice {
    int first = 0;
    int count = 0;
  };
  struct Row {
    std::vector<uint8_t> bytes;
    std::vector<uint32_t> sizes;
  };

  void transformRow(const uint16_t *pixels, int row);
  const int16_t *coefficients(int row, const Slice &slice) const;
  uint64_t bits(int quantizer);
  int finestWithin(uint64_t budget);
  void writeRow(int row, int quantizer);
  template <typename Work> void eachRow(Work work);
  void writeFrame();

  const PhMovieFormat _format;
  int _columns = 0; // of macroblocks
  int _rows = 0;
  int _chromaBlocks = 2; // a macroblock has of each of the two
  std::vector<Slice> _slices;
  uint64_t _budget = 0; // bits a picture

  // As they are coded, an eighth being one: those of a slice together.
  std::vector<int16_t> _coefficients;
  std::vector<Row> _alpha;
  std::vector<Row> _coded;
  std::vector<uint64_t> _rowBits;
  std::vector<uint8_t> _frame;
  int _quantizer = 1;
};
