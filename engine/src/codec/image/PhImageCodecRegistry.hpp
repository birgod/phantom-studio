#pragma once

#include "PhApi.hpp"
#include "PhImageCodec.hpp"
#include "PhServerInterface.hpp"
#include <memory>

class PH_API PhImageCodecRegistry : public PhServerInterface {
  static PhImageCodecRegistry *_instance;

  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhImageCodecRegistry();
  ~PhImageCodecRegistry() override;

  static PhImageCodecRegistry *instance() { return _instance; }

  PhImageCodecRegistry(const PhImageCodecRegistry &) = delete;
  PhImageCodecRegistry &operator=(const PhImageCodecRegistry &) = delete;
  PhImageCodecRegistry(PhImageCodecRegistry &&) = delete;
  PhImageCodecRegistry &operator=(PhImageCodecRegistry &&) = delete;

  bool initialize() override;
  void finalize() override;

  void registerCodec(std::shared_ptr<PhImageCodecInterface> codec);
  void unregisterCodec(const char *name);

  // Returns the last-registered codec that can handle the given data/extension.
  PhImageCodecInterface *findCodec(const uint8_t *header, size_t headerSize,
                                   const char *ext) const;
};
