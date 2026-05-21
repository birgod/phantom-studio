#pragma once

#include "PhSceneContainer3dCodec.hpp"

class PhGltfCodec : public PhSceneContainer3dCodecInterface {
public:
  const char *name() const override;
  bool canDecode(const char *ext) const override;
  bool decode(const std::string &filepath, PhSceneContainer3dDecodeResult &out,
              const PhSceneContainer3dDecodeParams &params = {}) const override;
};
