#pragma once

#include "reflection/PhApi.hpp"
#include "render/PhOutputColor.hpp"
#include "render/PhOutputCompositor.hpp"
#include "scene/PhFrameRate.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class PhAudioTap;
class PhDisplayClock;
struct PhTimecodeFrame;
template <typename Frame> class PhSensorOf;

// What a target can do beyond taking pictures. Both fields are about things the
// server has to arrange for, not things the target does alone: audio has to be
// pulled from a bus, and a target with its own clock asks for frames instead of
// being handed them.
struct PhOutputTargetCaps {
  bool acceptsAudio = false;  // carries sound as well as picture (NDI, SDI)
  bool providesClock = false; // hardware clock drives presentation (DeckLink)
  // Present on the application thread. Targets opt out so editor UI load never
  // limits their frame delivery: a GUI thread that stalls for a few frames --
  // a panel rebuilding, a 4K editor presenting -- would otherwise drop them.
  bool requiresMainThread = true;
  // The target keeps present() and close() apart itself and takes
  // PhGpuServer::renderMutex() itself where it needs it, so the output worker
  // may call present() without holding any server lock. A window needs this:
  // its swapchain present can wait on the window's own (main) thread -- DXGI
  // sends it messages -- and the main thread must never be left waiting on the
  // worker's present in return. Only meaningful with !requiresMainThread.
  bool selfSynchronized = false;
};

// Somewhere the engine's picture goes: a window, NDI / DeckLink / a recorder
// as plugins. Lifecycle runs on the main thread; presentation runs there by
// default, or on the output worker when caps() opts out.
//
// Built by a PhOutputResource, which is the asset a scene points at and where
// this device's parameters are authored. A target therefore takes no generic
// parameter struct: whatever it needs it was handed by the resource that made
// it, which is the only thing that knows what this kind of device has.
//
// A target is handed **layers**, not a finished image, and composites them with
// the shared PhOutputCompositor into whatever surface it owns -- a swapchain,
// an offscreen texture it then reads back and sends. Two consequences worth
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
  // Layers draw back-to-front (first = bottom). Main thread unless
  // caps().requiresMainThread is false; never called concurrently with itself.
  // With caps().selfSynchronized it may run concurrently with close() and the
  // other main-thread calls, and must keep itself safe against them.
  //
  // ⚠️ The layer textures are canvas masters that runtimes keep rendering on
  // their own threads, cycled -- and SDL picks a cycled texture's backing when
  // a pass is recorded, not when it is submitted. Reads of them must therefore
  // be recorded *and* submitted under PhGpuServer::renderMutex(), or they can
  // bind a backing nothing has written yet and show a stale or garbage frame.
  // On the output worker the server already holds it around present(), except
  // for a selfSynchronized target; that one and a main-thread target take it
  // themselves, after anything that can wait.
  virtual void present(PhOutputCompositor &compositor,
                       const std::vector<PhOutputFeed> &layers) = 0;

  // Whether the last present() put its frame on its way, asked right after it
  // on the same thread. False when it had nowhere to put it -- a window with no
  // swapchain image free this instant -- in which case the server offers the
  // same frame again on its next poll instead of counting it as shown. A frame
  // given up on there is one the audience never sees: the screen holds the one
  // before for an extra refresh, which is a stutter.
  virtual bool lastPresentDelivered() const { return true; }

  // The refresh of the display this target puts its frames on, when it puts
  // them on one and its blanks can be watched. The scenes drawing for it time
  // their steps by it, and the statistics count what the display showed by it
  // (see PhDisplayClock). Null for a target with no display of its own -- a
  // stream, a recorder -- or none that can be watched.
  virtual std::shared_ptr<PhDisplayClock> displayClock() const {
    return nullptr;
  }

  // The rate frames are arriving at (the source scene's target rate). A target
  // that declares a rate to whatever is downstream -- NDI writes one into every
  // frame, and receivers pace themselves by it -- uses this instead of assuming
  // one. Called when the rate becomes known and again when it changes; targets
  // whose rate is fixed by hardware ignore it. Same thread as present().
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

  // Where the timecode each frame carries comes from: a timecode device's
  // sensor (PhOutputResource::timecode), or null for none. The target reads it
  // (phTimecodeAt) for the moment a frame goes out -- for a card scheduling
  // ahead, the moment it will be shown -- and writes it where its signal keeps
  // one: NDI's frame timecode, RP 188 on SDI. A target whose signal has
  // nowhere to put one ignores it. Same thread as present().
  virtual void
  setTimecodeSource(std::shared_ptr<PhSensorOf<PhTimecodeFrame>> source) {
    (void)source;
  }

  // True once the target wants to be torn down (e.g. its window was closed).
  virtual bool closeRequested() const { return false; }

  // The SDL window it shows in, for one that is a window: what a key or a
  // click on that window is matched to. 0 for a stream or a card.
  virtual uint32_t windowId() const { return 0; }

  // Short human-readable description of where this goes (for editor lists).
  virtual std::string describe() const { return "Output"; }

  // What the signal is to carry (PhOutputResource::outputColor), set by the
  // server between the target being built and opened. A target that can carry
  // HDR configures its surface and its signal's metadata for it at open() and
  // passes phOutputColorSpace(outputColor()) to the compositor; one that
  // cannot sends SDR whatever this says.
  void setOutputColor(PhOutputColor color) { _outputColor = color; }
  PhOutputColor outputColor() const { return _outputColor; }

  // The mastering display and light levels an HDR signal declares
  // (PhOutputResource's hdr* properties), set by the server with the colour.
  void setHdrMetadata(const PhHdrMetadata &metadata) {
    _hdrMetadata = metadata;
  }
  const PhHdrMetadata &hdrMetadata() const { return _hdrMetadata; }

  // What the signal carries once open: outputColor()'s space, or SDR where
  // the target could not carry that -- a window on a display not in HDR mode,
  // a device that sends SDR only. What the editor reports, and what a test
  // asks of a target. Read on the thread that opened it.
  PhColorSpace signalColor() const { return _signalColor; }

protected:
  // A target that carries HDR states it in open(), when it knows.
  void setSignalColor(const PhColorSpace &color) { _signalColor = color; }

private:
  PhOutputColor _outputColor = PhOutputColor::Sdr;
  PhHdrMetadata _hdrMetadata;
  PhColorSpace _signalColor;
};
