#pragma once

#include "core/PhPointCloud.hpp"
#include "reflection/PhVariant.hpp"
#include <reflection/PhApi.hpp>

#include <string>
#include <unordered_map>

using PhPointCloudCodecParams = std::unordered_map<std::string, PhVariant>;

class PH_API PhPointCloudCodecInterface {
public:
  virtual ~PhPointCloudCodecInterface() = default;

  virtual const char *name() const = 0;

  // ext: lowercase extension without dot (e.g. "pcd", "ply").
  virtual bool canDecode(const char *ext) const = 0;
  virtual bool decode(const std::string &filepath, PhPointCloud &out,
                      const PhPointCloudCodecParams &params = {}) const = 0;

  virtual bool canEncode(const char *ext) const = 0;
  virtual bool encode(const std::string &filepath, const PhPointCloud &cloud,
                      const PhPointCloudCodecParams &params = {}) const = 0;
};
