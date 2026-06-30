#pragma once

#include "PhApi.hpp"
#include "PhPointCloudCodec.hpp"
#include <memory>

class PH_API PhPointCloudCodecRegistry {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

  PhPointCloudCodecRegistry();
  ~PhPointCloudCodecRegistry();

public:
  static PhPointCloudCodecRegistry &getInstance();

  PhPointCloudCodecRegistry(const PhPointCloudCodecRegistry &) = delete;
  PhPointCloudCodecRegistry &
  operator=(const PhPointCloudCodecRegistry &) = delete;
  PhPointCloudCodecRegistry(PhPointCloudCodecRegistry &&) = delete;
  PhPointCloudCodecRegistry &operator=(PhPointCloudCodecRegistry &&) = delete;

  void registerCodec(std::shared_ptr<PhPointCloudCodecInterface> codec);
  void unregisterCodec(const char *name);

  PhPointCloudCodecInterface *findDecoder(const char *ext) const;
  PhPointCloudCodecInterface *findEncoder(const char *ext) const;
};
