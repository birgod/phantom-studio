#pragma once

#include "codec/3d/Ph3dCodec.hpp"

class PhGltfCodec : public Ph3dCodecInterface {
public:
  const char *name() const override;
  const std::vector<std::string> &extensions() const override;
  bool decode(const std::string &filepath, Ph3dDecodeResult &out,
              const Ph3dDecodeParams &params = {}) const override;
  std::vector<Ph3dCompanionFile>
  companionsOf(const std::string &filepath) const override;
};
