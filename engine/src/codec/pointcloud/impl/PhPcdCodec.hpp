#pragma once

#include "codec/pointcloud/PhPointCloudCodec.hpp"
#include "reflection/PhApi.hpp"

// PCD (Point Cloud Library): ascii, binary and binary_compressed (LZF, one
// field after another). x / y / z, colour (packed rgb / rgba) and intensity are
// read; a point with a NaN coordinate (an organised cloud's hole) is dropped.
// Written as binary with a packed rgba, which is what PCL reads as colour.
class PH_API PhPcdCodec : public PhPointCloudCodecInterface {
public:
  const char *name() const override { return "pcd"; }

  bool canDecode(const char *ext) const override;
  bool decode(const std::string &filepath, PhPointCloud &out,
              const PhPointCloudCodecParams &params = {}) const override;

  bool canEncode(const char *ext) const override;
  bool encode(const std::string &filepath, const PhPointCloud &cloud,
              const PhPointCloudCodecParams &params = {}) const override;
};
