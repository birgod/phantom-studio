#pragma once

#include "codec/pointcloud/PhPointCloudCodec.hpp"
#include "reflection/PhApi.hpp"

// PLY (Stanford polygon file): ASCII and both binary byte orders. The vertex
// element's x / y / z, colour (red green blue [alpha], or PCL's packed rgb) and
// intensity are read; other elements (faces) are skipped. Written as binary
// little endian, the point's GPU layout byte for byte.
class PH_API PhPlyCodec : public PhPointCloudCodecInterface {
public:
  const char *name() const override { return "ply"; }

  bool canDecode(const char *ext) const override;
  bool decode(const std::string &filepath, PhPointCloud &out,
              const PhPointCloudCodecParams &params = {}) const override;

  bool canEncode(const char *ext) const override;
  bool encode(const std::string &filepath, const PhPointCloud &cloud,
              const PhPointCloudCodecParams &params = {}) const override;
};
