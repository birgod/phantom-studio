#pragma once

#include "PhApi.hpp"
#include "PhImageCodec.hpp"
#include "PhServerInterface.hpp"
#include <memory>

class PH_API PhImageCodecServer : public PhServerInterface {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhImageCodecServer();
  ~PhImageCodecServer() override;

  PhImageCodecServer(const PhImageCodecServer &) = delete;
  PhImageCodecServer &operator=(const PhImageCodecServer &) = delete;
  PhImageCodecServer(PhImageCodecServer &&) = delete;
  PhImageCodecServer &operator=(PhImageCodecServer &&) = delete;

  bool initialize() override;
  void finalize() override;

  void registerCodec(std::shared_ptr<PhImageCodecInterface> codec);
  void unregisterCodec(const char *name);

  // Returns the last-registered codec that can handle the given data/extension.
  PhImageCodecInterface *findCodec(const uint8_t *header, size_t headerSize,
                                   const char *ext) const;
};
