#pragma once

#include "PhApi.hpp"
#include "PhSubsystem.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class PhVideoSink;

struct PhOutputInfo {
  uint64_t id = 0;
  std::string sceneId;
  std::string canvasId;
  std::string description; // sink-provided target description
};

// Routes canvas frames to video output sinks (SDL window now, NDI / DeckLink
// later). Each output binds a canvas {sceneId, canvasId} to a sink; the runtime
// renders that canvas's master texture to a frame and the server presents it.
// present() must run on the main thread (SDL window requirement).
class PH_API PhOutputServer : public PhSubsystem {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhOutputServer();
  ~PhOutputServer() override;

  bool initialize() override;
  void finalize() override;

  // Bind a canvas to a sink (takes ownership, opens it). Returns an output id,
  // or 0 on failure.
  uint64_t addOutput(const std::string &sceneId, const std::string &canvasId,
                     std::unique_ptr<PhVideoSink> sink);
  void removeOutput(uint64_t outputId);
  void clear();
  size_t outputCount() const;
  std::vector<PhOutputInfo> getOutputs() const;

  // Present the latest frame of every output's canvas. Main thread.
  void present();
};
