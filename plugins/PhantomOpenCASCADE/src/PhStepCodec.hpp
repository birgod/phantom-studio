#pragma once

#include "codec/3d/Ph3dCodec.hpp"

// STEP files (AP203, AP214, AP242) as triangle meshes. The assembly is the
// result's hierarchy; a part placed many times is one set of primitives that
// many nodes draw, one primitive per colour.
//
// The conversion is cached (PhStepCache), as the resource reads its file again
// whenever a mesh it let go of is wanted back.
//
// Params (all optional):
//   upAxis    "y" or "z" (default): the file's up, which STEP does not say
//   maxError  largest distance a triangle may stray from its surface, in
//             metres; by the size of each part unless given
// unitScale is not one: a STEP file states its unit.
class PhStepCodec : public Ph3dCodecInterface {
public:
  const char *name() const override;
  const std::vector<std::string> &extensions() const override;
  bool decode(const std::string &filepath, Ph3dDecodeResult &out,
              const Ph3dDecodeParams &params = {}) const override;
  // Until the cache has it, for a file large enough to take a while.
  bool needsConversion(const std::string &filepath) const override;
};
