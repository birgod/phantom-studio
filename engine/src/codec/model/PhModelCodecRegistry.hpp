#pragma once

#include "PhApi.hpp"
#include "PhModelCodec.hpp"
#include "PhServerInterface.hpp"
#include <memory>

class PH_API PhModelCodecRegistry : public PhServerInterface {
  static PhModelCodecRegistry *_instance;

  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhModelCodecRegistry();
  ~PhModelCodecRegistry() override;

  static PhModelCodecRegistry *instance() { return _instance; }

  PhModelCodecRegistry(const PhModelCodecRegistry &) = delete;
  PhModelCodecRegistry &operator=(const PhModelCodecRegistry &) = delete;
  PhModelCodecRegistry(PhModelCodecRegistry &&) = delete;
  PhModelCodecRegistry &operator=(PhModelCodecRegistry &&) = delete;

  bool initialize() override;
  void finalize() override;

  void registerCodec(std::shared_ptr<PhModelCodecInterface> codec);
  void unregisterCodec(const char *name);

  // Returns the last-registered codec that can handle the given extension.
  PhModelCodecInterface *findCodec(const char *ext) const;
};
