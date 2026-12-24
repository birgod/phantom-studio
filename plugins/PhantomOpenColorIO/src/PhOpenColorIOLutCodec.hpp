#pragma once

#include <codec/color/PhColorLutCodec.hpp>

// Lookup tables and colour corrections through OpenColorIO: the ones no codec
// of the engine's reads, a 1D `.cube` among them. It is asked after those
// (PhMeta::Priority).
//
// A file that is one 3D table over 0..1 is taken entry for entry. Anything else
// -- curves, a matrix, a CDL, several steps -- is worked out on a grid of 65
// entries a side, straight between them.
class PhOpenColorIOLutCodec : public PhColorLutCodecInterface {
public:
  const char *name() const override { return "opencolorio"; }
  const std::vector<std::string> &extensions() const override;
  bool decode(const uint8_t *data, size_t size, std::string_view ext,
              PhColorLut &out, std::string &error) const override;
};
