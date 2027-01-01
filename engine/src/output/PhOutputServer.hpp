#pragma once

#include "core/PhSubsystem.hpp"
#include "math/PhVector.hpp"
#include "output/PhOutputLayout.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <optional>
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

// How an output has done since its statistics were last reset.
//
// ⚠️ "Shown" means handed to the device -- the submit of the present -- not
// lit on the panel: the display adds its own wait for the refresh and its
// scan-out on top, which nothing on this side can see. What is here is the
// part of the delay the engine owns, and the regularity of what it delivers.
struct PH_API PhOutputStats {
  uint64_t outputId = 0;
  std::string sceneId;
  std::string canvasId;
  // The scene the frames began in (PhFrameStamp origin): a 3D scene when the
  // canvas shows one of its cameras, the canvas's own scene otherwise.
  std::string originSceneId;
  uint64_t framesShown = 0;
  // From the origin frame being drawn to its output frame being handed over.
  double latencyAvgMs = 0.0;
  double latencyMaxMs = 0.0;
  // From the canvas frame being drawn to it being handed over: the output's
  // own share of the latency.
  double handoverAvgMs = 0.0;
  // Output frames whose origin picture had not changed since the previous one,
  // and origin steps whose picture never made it to any. While the source is
  // moving, both read as a stutter on screen. A source holding still draws
  // nothing new, so then every frame is a repeat and that is as it should be.
  uint64_t repeatedFrames = 0;
  uint64_t skippedFrames = 0;
  // Frames of the canvas's own rate that nothing was handed over for while its
  // scene played, or of the rate of the scene it shows while only that did:
  // what is missing from the motion, whoever was late. A scene that stands
  // still owes none.
  uint64_t droppedFrames = 0;
  // Time between consecutive output frames handed over: its spread is the
  // jitter the audience sees as uneven motion.
  double intervalAvgMs = 0.0;
  double intervalJitterMs = 0.0; // standard deviation
  double intervalMaxMs = 0.0;
  // Presents the device could not take at that instant, offered again.
  uint64_t retriedPresents = 0;

  // By the display's own refresh, for a target whose display can be watched
  // (PhDisplayClock); zero otherwise. Refreshes that brought no new frame, and
  // frames replaced before any refresh showed them: the stutter as the
  // audience sees it, which an even handover interval can still hide when the
  // frames sit right on a refresh. Counted from when each frame was handed
  // over -- a device that finishes one after its refresh shows it a refresh
  // later than counted. A source slower than the display repeats by design.
  double refreshHz = 0.0;
  uint64_t refreshesRepeated = 0;
  uint64_t framesNeverShown = 0;
  // How long before the refresh that shows it each frame was handed over: the
  // room it had either way. Near zero is a frame about to miss its refresh.
  double refreshMarginAvgMs = 0.0;
  double refreshMarginMinMs = 0.0;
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
// PhOutputLayerComponent sends the canvas it sits on, fitted to its device. One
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
// Where a point on an output window lands: the canvas drawn there and the
// point in that canvas's pixels (origin top left).
struct PhOutputPointerHit {
  std::string sceneId;
  std::string canvasId;
  float x = 0.0f;
  float y = 0.0f;
};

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
  std::vector<PhOutputInfo> outputs() const;

  // Delivery statistics per output (see PhOutputStats), and starting them
  // over -- before a run whose numbers are wanted on their own.
  std::vector<PhOutputStats> outputStats() const;
  void resetOutputStats();

  // Reconcile the live outputs against the screens of every open output scene,
  // placed by PhOutputBindings. Cheap and idempotent: outputs that are already
  // right are left running, so this is also what binds them when an output
  // scene is opened and retires them when it is closed.
  void syncOutputs();

  // A point on an output window (its logical pixels, as SDL reports them),
  // back through the composite: the topmost canvas drawn under it. Nothing
  // off every canvas, or for a window that is no output's. Main thread.
  std::optional<PhOutputPointerHit> locateWindowPoint(uint32_t windowId,
                                                      float x, float y) const;

  // The way back: where on the window a canvas's pixel is drawn, the topmost
  // when the window shows the canvas more than once. Main thread.
  std::optional<PhVector2f> locateCanvasPoint(uint32_t windowId,
                                              const std::string &sceneId,
                                              const std::string &canvasId,
                                              float x, float y) const;

  // Reconcile outputs and present main-thread targets. Worker-capable targets
  // are presented independently by the server's presentation thread.
  void present();

private:
  // True when a target could not take a frame and is owed it again.
  bool presentTargets(bool workerThread);

  // Make a target's tap again when the bus it listens to changed width.
  void resizeAudioTaps();
};
