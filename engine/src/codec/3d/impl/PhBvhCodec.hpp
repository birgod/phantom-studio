#pragma once

#include "codec/3d/Ph3dCodec.hpp"

// BVH motion capture: a skeleton of nodes, unturned at rest, and its take as
// one animation. No meshes.
class PhBvhCodec : public Ph3dCodecInterface {
public:
  const char *name() const override;
  const std::vector<std::string> &extensions() const override;
  bool decode(const std::string &filepath, Ph3dDecodeResult &out,
              const Ph3dDecodeParams &params = {}) const override;
};
