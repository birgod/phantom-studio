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
  // What a new surface for this target should be. A device has a resolution it
  // is happiest at, and starting there means the common case needs no typing:
  // 1080p for a stream, whatever a card's mode is, a window's default size.
  int defaultWidth = 1920;
  int defaultHeight = 1080;
};

using PhOutputTargetFactory = std::function<std::unique_ptr<PhOutputTarget>(
    const PhOutputTargetParams &)>;

// Routes canvas frames to output targets. Each output binds a canvas
// {sceneId, canvasId} to a target; the runtime renders that canvas's master
// texture and the server hands every target the layers destined for it.
//
// Which canvases those are comes from the output layout scene: a canvas
// carrying a PhOutputComponent2d is a target surface, and what is placed on it
// is what that device shows. So crop, placement and edge blending are the
// ordinary 2D scene tools rather than an output editor of their own.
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

  // Reconcile the live outputs against the screens of every open output scene,
  // placed by PhOutputBindings. Cheap and idempotent: outputs that are already
  // right are left running, so this is also what binds them when an output
  // scene is opened and retires them when it is closed.
  void syncOutputs();

  // Present the latest frame of every output's canvas. Main thread.
  void present();

private:
  // Pull the mixer from the frame loop when no audio device is doing it, so a
  // machine with no sound card can still send sound.
  void driveAudioIfUnclocked();
};
