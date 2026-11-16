#pragma once

#include <codec/pointcloud/PhPointCloudCodec.hpp>

class PhPclPointCloudCodec : public PhPointCloudCodecInterface {
public:
  static constexpr const char *CodecName = "pcl";

  const char *name() const override;
  bool canDecode(const char *ext) const override;
  bool decode(const std::string &filepath, PhPointCloud &out,
              const PhPointCloudCodecParams &params = {}) const override;

  bool canEncode(const char *ext) const override;
  bool encode(const std::string &filepath, const PhPointCloud &cloud,
              const PhPointCloudCodecParams &params = {}) const override;
};
