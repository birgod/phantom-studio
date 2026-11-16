#pragma once

#include <codec/3d/Ph3dCodec.hpp>

// Mesh formats through assimp, one primitive per assimp mesh with the node
// hierarchy baked into the vertices.
//
// Only formats nothing else in the engine reads are claimed, and only those
// this build of assimp can open (the conan recipe decides which importers are
// compiled). Each carries what the file does not say: its unit and its up axis.
//
// Params (all optional):
//   unitScale  metres per file unit; default per format (STL: millimetres)
//   recenter   move the bounds centre to the origin (default false)
class PhAssimpCodec : public Ph3dCodecInterface {
public:
  const char *name() const override;
  const std::vector<std::string> &extensions() const override;
  bool decode(const std::string &filepath, Ph3dDecodeResult &out,
              const Ph3dDecodeParams &params = {}) const override;
};
