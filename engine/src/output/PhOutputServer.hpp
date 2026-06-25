#pragma once

#include "PhApi.hpp"
#include "PhSubsystem.hpp"
#include "PhVideoSink.hpp"
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

struct PhOutputInfo {
  uint64_t id = 0;
  std::string sceneId;
  std::string canvasId;
  std::string description; // sink-provided target description
};

// A registered output sink type (built-in "window"; plugins add NDI/DeckLink).
struct PhVideoSinkTypeInfo {
  std::string type;         // stable key, e.g. "window"
  std::string displayName;  // "SDL Window"
  bool usesDisplay = false; // whether a screen/display selection applies
};

using PhVideoSinkFactory =
    std::function<std::unique_ptr<PhVideoSink>(const PhVideoSinkParams &)>;

class PhCompositeWindow;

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

  // Sink type registry. Plugins register their sink types at load time; the
  // editor enumerates them to build the "Add Output" UI.
  void registerSinkType(const PhVideoSinkTypeInfo &info,
                        PhVideoSinkFactory factory);
  std::vector<PhVideoSinkTypeInfo> getSinkTypes() const;

  // Bind a canvas to a sink (takes ownership, opens it). Returns an output id,
  // or 0 on failure.
  uint64_t addOutput(const std::string &sceneId, const std::string &canvasId,
                     std::unique_ptr<PhVideoSink> sink);
  // Bind a canvas to a sink created by a registered type's factory.
  uint64_t addOutput(const std::string &sceneId, const std::string &canvasId,
                     const std::string &sinkType,
                     const PhVideoSinkParams &params);
  // Update an output's normalized source crop live (0..1). No-op for unknown
  // ids or sinks that don't present a sub-region.
  void setOutputCrop(uint64_t outputId, float x, float y, float w, float h);
  // Update an output's normalized placement within its window live (0..1).
  void setOutputDstRect(uint64_t outputId, float x, float y, float w, float h);
  // Update an output's soft-edge blend live. No-op for non-window outputs.
  void setOutputBlend(uint64_t outputId, const PhEdgeBlend &blend);
  void removeOutput(uint64_t outputId);
  void clear();
  size_t outputCount() const;
  std::vector<PhOutputInfo> getOutputs() const;

  // Present the latest frame of every output's canvas. Main thread.
  void present();

private:
  // Find/create the per-display composite window for a layer; null on failure.
  PhCompositeWindow *ensureWindow(const PhVideoSinkParams &params,
                                  uint32_t key);
  // Destroy composite windows no output references anymore.
  void pruneWindows();
};
