#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

#include <memory>

class PhAsioBackend;

// PhantomASIO: audio interfaces through their ASIO drivers, as a device
// backend of PhAudioServer.
//
// It registers one backend and nothing else. What it owns is the driver model:
// one driver loaded at a time, on a thread of its own, with an interface's
// inputs and outputs as one device on one clock.
class PhAsioPlugin : public PhPlugin, public PhObject {
private:
  std::shared_ptr<PhAsioBackend> _backend;

public:
  ~PhAsioPlugin() override;

  bool initialize() override;
  void finalize() override;
};
