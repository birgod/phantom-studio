#pragma once

#include "PhApi.hpp"
#include "PhOutputLayout.hpp"
#include "PhSubsystem.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class PhOutputResource;

struct PhOutputInfo {
  uint64_t id = 0;
  std::string sceneId;
  std::string canvasId;
  std::string targetId;    // the output resource this goes through
  std::string description; // target-provided description
};

// Routes canvas frames to output targets. Each output binds a canvas
// {sceneId, canvasId} to the device its PhOutputResource describes; the runtime
// renders that canvas's master texture and the server hands every target the
// layers destined for it.
//
// Nothing here knows which kinds of device exist. An output resource is a
// reflected asset like any other, so a plugin adds a target by declaring a
// class -- there is no registration call and no list to be left out of.
//
// Which canvases those are comes from the open 2D scenes: every
// PhOutputComponent2d sends the canvas it sits on, fitted to its device. One
// canvas can carry several. Crop, placement and edge blending are a mapping
// canvas showing another one -- the ordinary 2D scene tools rather than an
// output editor of their own.
//
// Outputs pointing at the same resource become layers of one presentation.
// That is not a window quirk: it is what a video wall, a multiviewer and a
// multi-source stream all are. The device having an identity of its own is what
// makes "the same one" a thing you can point at rather than a naming
// convention.
//
// present() is called on the main thread for reconciliation and window
// targets. Targets that opt out of the main-thread requirement are driven by a
// dedicated worker so editor/UI load cannot reduce their input cadence.
class PH_API PhOutputServer : public PhSubsystem {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhOutputServer();
  ~PhOutputServer() override;

  bool initialize() override;
  void finalize() override;

  // Bind a canvas to the device `target` describes. Outputs naming the same
  // resource share one target. Returns an output id, or 0 on failure.
  uint64_t addOutput(const std::string &sceneId, const std::string &canvasId,
                     std::shared_ptr<PhOutputResource> target,
                     const PhOutputLayout &layout = {});

  // Live layout edits. Safe between presents; the layout is read each present.
  void setOutputLayout(uint64_t outputId, const PhOutputLayout &layout);
  void setOutputCrop(uint64_t outputId, float x, float y, float w, float h);
  void setOutputDstRect(uint64_t outputId, float x, float y, float w, float h);
  void setOutputBlend(uint64_t outputId, const PhEdgeBlend &blend);
  PhOutputLayout getOutputLayout(uint64_t outputId) const;

  void removeOutput(uint64_t outputId);

  // Drop every output whose device is of `typeName`, closing the targets built
  // from them.
  //
  // For a plugin on its way out: a target is an object of that module's
  // classes, so it has to be destroyed before the module is unmapped -- the
  // same reason codecs are refreshed and types unregistered there. Nothing else
  // needs this; an output going away in the ordinary course is noticed by
  // syncOutputs.
  void removeOutputsOfTargetType(const std::string &typeName);
  void clear();
  size_t outputCount() const;
  std::vector<PhOutputInfo> getOutputs() const;

  // Reconcile the live outputs against the screens of every open output scene,
  // placed by PhOutputBindings. Cheap and idempotent: outputs that are already
  // right are left running, so this is also what binds them when an output
  // scene is opened and retires them when it is closed.
  void syncOutputs();

  // Reconcile outputs and present main-thread targets. Worker-capable targets
  // are presented independently by the server's presentation thread.
  void present();

private:
  void presentTargets(bool workerThread);

  // Pull the mixer from the frame loop when no audio device is doing it, so a
  // machine with no sound card can still send sound.
  void driveAudioIfUnclocked();
};
