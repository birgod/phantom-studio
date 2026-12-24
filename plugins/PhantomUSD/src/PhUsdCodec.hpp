#pragma once

#include "codec/3d/Ph3dCodec.hpp"

// USD stages (.usd, .usda, .usdc, .usdz) as triangle meshes, with the layers
// and textures they name, wherever those are.
//
// A part's key is the path of the prim it comes from, so what is hung on one
// stays there when the file gains another. An instance's parts are the first
// one's, drawn by many nodes.
//
// Params (all optional), for a stage that does not say itself:
//   upAxis     "y" (default) or "z"
//   unitScale  metres per unit; 0.01 unless given, as USD has it
class PhUsdCodec : public Ph3dCodecInterface {
public:
  const char *name() const override;
  const std::vector<std::string> &extensions() const override;
  bool decode(const std::string &filepath, Ph3dDecodeResult &out,
              const Ph3dDecodeParams &params = {}) const override;
};
