#pragma once

#include "PhModelCodec.hpp"

class PhGltfCodec : public PhModelCodecInterface {
public:
  const char *name() const override;
  bool canDecode(const char *ext) const override;
  bool decode(const std::string &filepath, PhModelDecodeResult &out,
              const PhModelDecodeParams &params = {}) const override;
};
