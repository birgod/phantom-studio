#pragma once

#include "codec/splat/PhSplatCodec.hpp"
#include "reflection/PhApi.hpp"

// The PLY that 3D Gaussian Splatting trains into (and most tools write): a
// vertex per splat with x y z, f_dc_0..2 and f_rest_* (spherical harmonics),
// opacity (a logit), scale_0..2 (logs) and rot_0..3 (w x y z). Told from a
// PLY of plain points by its f_dc_0. Binary little endian; written so too.
class PH_API PhSplatPlyCodec : public PhSplatCodecInterface {
public:
  const char *name() const override { return "splat-ply"; }
  bool canDecode(std::string_view ext, std::string_view head) const override;
  bool decode(const std::string &path, PhGaussianSplats &out,
              std::string &error) const override;
  bool canEncode(std::string_view ext) const override;
  bool encode(const std::string &path, const PhGaussianSplats &splats,
              std::string &error) const override;
};

// The .splat the web viewers pass around (antimatter15/splat): 32 bytes a
// splat -- position and scale as floats, colour and opacity as bytes, the
// turn as four bytes (w x y z, (q + 1) * 128). No spherical harmonics.
class PH_API PhSplatFileCodec : public PhSplatCodecInterface {
public:
  const char *name() const override { return "splat"; }
  bool canDecode(std::string_view ext, std::string_view head) const override;
  bool decode(const std::string &path, PhGaussianSplats &out,
              std::string &error) const override;
  bool canEncode(std::string_view ext) const override;
  bool encode(const std::string &path, const PhGaussianSplats &splats,
              std::string &error) const override;
};
