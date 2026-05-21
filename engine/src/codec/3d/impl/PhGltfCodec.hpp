#pragma once

#include "Ph3dCodec.hpp"

class PhGltfCodec : public Ph3dCodecInterface {
public:
  const char *name() const override;
  bool canDecode(const char *ext) const override;
  bool decode(const std::string &filepath, Ph3dDecodeResult &out,
              const Ph3dDecodeParams &params = {}) const override;
};
