#pragma once

#include "codec/color/PhColorLutCodec.hpp"

// Adobe / Resolve `.cube`, 3D tables (PhColorLut::parseCube).
class PH_API PhCubeCodec : public PhColorLutCodecInterface {
public:
  const char *name() const override { return "cube"; }
  const std::vector<std::string> &extensions() const override;
  bool decode(const uint8_t *data, size_t size, std::string_view ext,
              PhColorLut &out, std::string &error) const override;
};