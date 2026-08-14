#pragma once

#include "PhApi.hpp"
#include "PhOutputConfig.hpp"
#include "PhOutputLayout.hpp"
#include "PhOutputTarget.hpp"
#include "PhSubsystem.hpp"
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

struct PhOutputInfo {
  uint64_t id = 0;
  std::string sceneId;
  std::string canvasId;
  std::string description; // target-provided description
};

// A registered output target type (built-in "window"; plugins add NDI /
// DeckLink / recorders).
struct PhOutputTargetTypeInfo {
  std::string type;         // stable key, e.g. "window"
  std::string displayName;  // "SDL Window"
  bool usesDisplay = false; // whether a screen selection applies
};

using PhOutputTargetFactory =
    std::function<std::unique_ptr<PhOutputTarget>(const PhOutputTargetParams &)>;

// Routes canvas frames to output targets. Each output binds a canvas
// {sceneId, canvasId} to a target with a layout (crop / placement / edge
// blend); the runtime renders that canvas's master texture and the server hands
// every target the layers destined for it.
//
// Outputs sharing a target -- same type and same group (a display for windows,
// a stream name for NDI) -- become layers of one presentation. That is not a
// window quirk: it is what a video wall, a multiviewer and a multi-source
// stream all are.
//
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

  // Target type registry. Plugins register at load time; the editor enumerates
  // them to build the "Add Output" UI.
  void registerTargetType(const PhOutputTargetTypeInfo &info,
                          PhOutputTargetFactory factory);
  void unregisterTargetType(const std::string &type);
  std::vector<PhOutputTargetTypeInfo> getTargetTypes() const;

  // Bind a canvas to a target created by a registered type's factory. Outputs
  // that resolve to the same target group share it. Returns an output id, or 0
  // on failure.
  // `audioBus` names the mix a sound-carrying target sends (empty = master);
  // it is ignored by targets that only take pictures.
  uint64_t addOutput(const std::string &sceneId, const std::string &canvasId,
                     const std::string &targetType,
                     const PhOutputTargetParams &params,
                     const PhOutputLayout &layout = {},
                     const std::string &audioBus = {});

  // Live layout edits. Safe between presents; the layout is read each present.
  void setOutputLayout(uint64_t outputId, const PhOutputLayout &layout);
  void setOutputCrop(uint64_t outputId, float x, float y, float w, float h);
  void setOutputDstRect(uint64_t outputId, float x, float y, float w, float h);
  void setOutputBlend(uint64_t outputId, const PhEdgeBlend &blend);
  PhOutputLayout getOutputLayout(uint64_t outputId) const;

  void removeOutput(uint64_t outputId);
  void clear();
  size_t outputCount() const;
  std::vector<PhOutputInfo> getOutputs() const;

  // Which target instance an output resolves to, whether or not it is running.
  // The editor asks so that a mapping view can group outputs by target before
  // any scene is open -- and asks *here* so the rule exists once.
  std::string targetKeyFor(const PhOutputConfig &config,
                           const PhOutputBinding &binding) const;

  // Reconcile the live outputs against PhOutputSettings / PhOutputBindings.
  // Cheap and idempotent: outputs that are already right are left running, so
  // this is also what re-binds an output when its scene finally opens.
  void syncFromSettings();

  // Present the latest frame of every output's canvas. Main thread.
  void present();

private:
  // Pull the mixer from the frame loop when no audio device is doing it, so a
  // machine with no sound card can still send sound.
  void driveAudioIfUnclocked();
};
