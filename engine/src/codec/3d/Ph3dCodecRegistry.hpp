#pragma once

#include "Ph3dCodec.hpp"
#include "PhApi.hpp"
#include <memory>

class PH_API Ph3dCodecRegistry {
  struct Impl;
  std::unique_ptr<Impl> _impl;

  Ph3dCodecRegistry();
  ~Ph3dCodecRegistry();

public:
  static Ph3dCodecRegistry &getInstance();

  Ph3dCodecRegistry(const Ph3dCodecRegistry &) = delete;
  Ph3dCodecRegistry &operator=(const Ph3dCodecRegistry &) = delete;
  Ph3dCodecRegistry(Ph3dCodecRegistry &&) = delete;
  Ph3dCodecRegistry &operator=(Ph3dCodecRegistry &&) = delete;

  void registerCodec(std::shared_ptr<Ph3dCodecInterface> codec);
  void unregisterCodec(const char *name);

  // Returns the last-registered codec that can handle the given extension.
  Ph3dCodecInterface *findCodec(const char *ext) const;
};
