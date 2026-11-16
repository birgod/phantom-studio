#pragma once

#include <codec/3d/Ph3dCodec.hpp>

// DXF drawings as line meshes, one primitive per layer.
//
// dime parses the file and explodes the block references; its converter turns
// every curve into segments. What this adds is what the converter decides
// badly for a scene: it buckets geometry by colour and loses the layers, and it
// resolves BYBLOCK only against an INSERT that has a colour of its own. Here
// the colour is resolved per entity and carried on the vertices, and the layer
// is what groups.
//
// Params (all optional):
//   unitScale  metres per drawing unit; default from $INSUNITS, else mm
//   maxError   largest distance a segment may stray from its curve, in metres
//   recenter   move the drawing's bounds centre to the origin (default true)
class PhDimeCodec : public Ph3dCodecInterface {
public:
  const char *name() const override;
  const std::vector<std::string> &extensions() const override;
  bool decode(const std::string &filepath, Ph3dDecodeResult &out,
              const Ph3dDecodeParams &params = {}) const override;
};
