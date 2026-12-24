#pragma once

#include <reflection/PhApi.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

class PhColorLut;

// Reads a kind of lookup table file: 3D `.cube`, and what plugins add (3dl,
// spi3d, CLF, CDL). Discovered like every codec (PhCodecRegistry).
//
// Whatever the file is made of -- curves, a matrix, several tables -- what
// comes out is one table over a picture's signal (PhColorLutInput::Signal).
class PH_API PhColorLutCodecInterface {
public:
  virtual ~PhColorLutCodecInterface() = default;

  virtual const char *name() const = 0;
  // Lowercase extensions without the dot.
  virtual const std::vector<std::string> &extensions() const = 0;

  // ext: lowercase extension without dot. The formats are text of many makers
  // with nothing at the start to tell them by, so whether a file is one of
  // these is found by reading it: false with the reason in `error`, `out` as it
  // was, and the next codec of the extension is asked.
  virtual bool decode(const uint8_t *data, size_t size, std::string_view ext,
                      PhColorLut &out, std::string &error) const = 0;
};