#pragma once

#include "PhApi.hpp"
#include "PhModelCodec.hpp"
#include "PhServerInterface.hpp"
#include <memory>

class PH_API PhModelCodecServer : public PhServerInterface {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhModelCodecServer();
  ~PhModelCodecServer() override;

  PhModelCodecServer(const PhModelCodecServer &) = delete;
  PhModelCodecServer &operator=(const PhModelCodecServer &) = delete;
  PhModelCodecServer(PhModelCodecServer &&) = delete;
  PhModelCodecServer &operator=(PhModelCodecServer &&) = delete;

  bool initialize() override;
  void finalize() override;

  void registerCodec(std::shared_ptr<PhModelCodecInterface> codec);
  void unregisterCodec(const char *name);

  // Returns the last-registered codec that can handle the given extension.
  PhModelCodecInterface *findCodec(const char *ext) const;
};
