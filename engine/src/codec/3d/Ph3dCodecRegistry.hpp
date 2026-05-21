#pragma once

#include "Ph3dCodec.hpp"
#include "PhApi.hpp"
#include "PhServerInterface.hpp"
#include <memory>

class PH_API Ph3dCodecRegistry : public PhServerInterface {
  static Ph3dCodecRegistry *_instance;

  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  Ph3dCodecRegistry();
  ~Ph3dCodecRegistry() override;

  static Ph3dCodecRegistry *instance() { return _instance; }

  Ph3dCodecRegistry(const Ph3dCodecRegistry &) = delete;
  Ph3dCodecRegistry &operator=(const Ph3dCodecRegistry &) = delete;
  Ph3dCodecRegistry(Ph3dCodecRegistry &&) = delete;
  Ph3dCodecRegistry &operator=(Ph3dCodecRegistry &&) = delete;

  bool initialize() override;
  void finalize() override;

  void registerCodec(std::shared_ptr<Ph3dCodecInterface> codec);
  void unregisterCodec(const char *name);

  // Returns the last-registered codec that can handle the given extension.
  Ph3dCodecInterface *findCodec(const char *ext) const;
};
