#pragma once

#include "PhApi.hpp"
#include "PhSceneContainer3dCodec.hpp"
#include "PhServerInterface.hpp"
#include <memory>

class PH_API PhSceneContainer3dCodecRegistry : public PhServerInterface {
  static PhSceneContainer3dCodecRegistry *_instance;

  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSceneContainer3dCodecRegistry();
  ~PhSceneContainer3dCodecRegistry() override;

  static PhSceneContainer3dCodecRegistry *instance() { return _instance; }

  PhSceneContainer3dCodecRegistry(const PhSceneContainer3dCodecRegistry &) =
      delete;
  PhSceneContainer3dCodecRegistry &
  operator=(const PhSceneContainer3dCodecRegistry &) = delete;
  PhSceneContainer3dCodecRegistry(PhSceneContainer3dCodecRegistry &&) = delete;
  PhSceneContainer3dCodecRegistry &
  operator=(PhSceneContainer3dCodecRegistry &&) = delete;

  bool initialize() override;
  void finalize() override;

  void registerCodec(std::shared_ptr<PhSceneContainer3dCodecInterface> codec);
  void unregisterCodec(const char *name);

  // Returns the last-registered codec that can handle the given extension.
  PhSceneContainer3dCodecInterface *findCodec(const char *ext) const;
};
