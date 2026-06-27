#pragma once

#include "PhApi.hpp"
#include "PhImageCodec.hpp"
#include <memory>

class PH_API PhImageCodecRegistry {
  struct Impl;
  std::unique_ptr<Impl> _impl;

  PhImageCodecRegistry();
  ~PhImageCodecRegistry();

public:
  static PhImageCodecRegistry &getInstance();

  PhImageCodecRegistry(const PhImageCodecRegistry &) = delete;
  PhImageCodecRegistry &operator=(const PhImageCodecRegistry &) = delete;
  PhImageCodecRegistry(PhImageCodecRegistry &&) = delete;
  PhImageCodecRegistry &operator=(PhImageCodecRegistry &&) = delete;

  void registerCodec(std::shared_ptr<PhImageCodecInterface> codec);
  void unregisterCodec(const char *name);

  // Returns the last-registered codec that can handle the given data/extension.
  PhImageCodecInterface *findCodec(const uint8_t *header, size_t headerSize,
                                   const char *ext) const;

  // Returns the last-registered codec that can encode the given extension.
  PhImageCodecInterface *findEncoder(const char *ext) const;
};
