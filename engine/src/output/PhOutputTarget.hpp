#pragma once

#include "PhApi.hpp"
#include "PhFrameRate.hpp"
#include "PhLayerCompositor.hpp"
#include <cstdint>
#include <string>
#include <vector>

class PhAudioTap;

// What a target can do beyond taking pictures. Both fields are about things the
// server has to arrange for, not things the target does alone: audio has to be
// pulled from a bus, and a target with its own clock asks for frames instead of
// being handed them.
struct PhOutputTargetCaps {
  bool acceptsAudio = false;  // carries sound as well as picture (NDI, SDI)
  bool providesClock = false; // hardware clock drives presentation (DeckLink)
};

// Creation parameters passed to a target factory. Targets read the fields they
// care about: a window uses display/fullscreen/size, a stream uses the title as
// its stream name, a capture card uses it as the device name.
struct PhOutputTargetParams {
  std::string title = "Phantom Output";
  uint32_t display = 0; // SDL_DisplayID (targets that occupy a screen)
  bool fullscreen = false;
  int width = 1280;
  int height = 720;
  // Which piece of hardware or endpoint, for targets that address one (a
  // capture card, an interface). Empty means the target's own default. Comes
  // from the machine-local binding, never from the project.
  std::string deviceId;
};

// Somewhere the engine's picture goes: a window now, NDI / DeckLink / a
// recorder as plugins. Lifecycle and presentation run on the main thread.
//
// A target is handed **layers**, not a finished image, and composites them with
// the shared PhLayerCompositor into whatever surface it owns -- a swapchain, an
// offscreen texture it then reads back and sends. Two consequences worth
// stating: several sources can share one target (a video wall on one screen, or
// several canvases in one NDI stream) with no extra code per target, and a
// readback target sends the *composited* image, so crop, placement and edge
// blend are already applied to what leaves the machine.
class PH_API PhOutputTarget {
public:
  virtual ~PhOutputTarget() = default;

  virtual PhOutputTargetCaps caps() const { return {}; }

  // Acquire resources (window, stream, device). Main thread.
  virtual bool open() = 0;
  virtual void close() = 0;

  // Composite `layers` and put the result wherever this target presents to.
  // Layers draw back-to-front (first = bottom). Main thread.
  virtual void present(PhLayerCompositor &compositor,
                       const std::vector<PhCompositeLayer> &layers) = 0;

  // The rate frames are arriving at (the source scene's target rate). A target
  // that declares a rate to whatever is downstream -- NDI writes one into every
  // frame, and receivers pace themselves by it -- uses this instead of assuming
  // one. Called when the rate becomes known and again when it changes; targets
  // whose rate is fixed by hardware ignore it. Main thread.
  //
  // A ratio rather than a number of frames per second, because that is what the
  // rate is: 59.94 means 60000/1001, and the nearest double is a different
  // rate that drifts a frame every quarter of an hour (see PhFrameRatio).
  virtual void setFrameRate(PhFrameRatio ratio) { (void)ratio; }

  // Where this target's sound comes from, when caps().acceptsAudio. The tap is
  // a ring the mixer writes one bus into; the target drains it on whatever
  // thread and clock it sends on, which is why it is handed a tap rather than
  // called back with samples. Owned by the server, and null when the output
  // carries no audio.
  virtual void setAudioTap(PhAudioTap *tap) { (void)tap; }

  // True once the target wants to be torn down (e.g. its window was closed).
  virtual bool closeRequested() const { return false; }

  // Short human-readable description of where this goes (for editor lists).
  virtual std::string describe() const { return "Output"; }
};
