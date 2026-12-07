#pragma once

#include <cstddef>
#include <cstdint>

// The factors of a conversion between 8-bit Y'CbCr and RGB, as the kernels
// take them: signed 16-bit fixed point, worked with a multiply that keeps the
// high half of the product. core/PhYuvConversion makes them from a matrix
// and a range; the comments there say how they are scaled.
struct PhSimdYuvDecode {
  int16_t lumaOffset; // 16 at video range, 0 at full
  int16_t luma;       // times 2^14
  int16_t red;        // red from Cr, times 2^13
  int16_t greenCb;    // green from Cb (negative), times 2^13
  int16_t greenCr;    // green from Cr (negative), times 2^13
  int16_t blue;       // blue from Cb, times 2^13
};

struct PhSimdYuvEncode {
  int16_t lumaBias;            // the luma offset times 64, plus 32 to round
  int16_t lumaR, lumaG, lumaB; // times 2^15
  int16_t cbR, cbG, cbB;       // times 2^15
  int16_t crR, crG, crB;       // times 2^15
};

// A row of `pixels` UYVY (Cb Y0 Cr Y1 for each two) to BGRA, and back. An
// odd row's last pair holds one pixel: read alone, written with its luma
// twice. Going to UYVY, a pair's chroma is that of the sum of its two
// pixels. The same bytes on every instruction set.
void phSimdUyvyToBgra(const uint8_t *uyvy, uint8_t *bgra, size_t pixels,
                      const PhSimdYuvDecode &factors);
void phSimdBgraToUyvy(const uint8_t *bgra, uint8_t *uyvy, size_t pixels,
                      const PhSimdYuvEncode &factors);
