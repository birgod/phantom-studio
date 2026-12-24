#pragma once

#include "core/PhRef.hpp"
#include "math/PhVector.hpp"
#include "output/PhOutputBinding.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhOutputColor.hpp"
#include "resource/PhResource.hpp"

#include <cstdint>
#include <memory>
#include <string>

class PhSensorSourceResource;
class PhOutputTarget;
struct PhTimecodeFrame;
template <typename Frame> class PhSensorOf;

/**
 * @brief An asset that a picture leaves the machine through
 *
 * The mirror of PhMediaResource. Both are how this engine references a device:
 * through PhRef, the property panel's picker and asset serialization.
 * PhMediaResource opens to something that *produces* frames; this opens to
 * something that *takes* them, and PhOutputLayerComponent points at one the way
 * a media player points at a movie.
 *
 * **The resource declares a role; the binding says who plays it here.** What
 * kind of device this is and everything about the signal it carries -- a stream
 * name, a video mode, which audio bus -- is a property of the show and belongs
 * in the project. *Which* screen or card fills that role, and how it sits on
 * this desk, is true of one computer only and arrives from PhOutputBindings
 * (User scope). createTarget() is where the two halves meet.
 *
 * **The target is created here but not opened here.** A resource is enabled on
 * the runtime thread that owns the component referencing it, and a window can
 * only be created on the main thread -- so this stays a pure factory and
 * PhOutputServer, which already presents on the main thread, does the opening,
 * the sharing and the closing. That is the one place this is not symmetrical
 * with PhMediaResource, where a live source is owned by the resource: an input
 * is pulled by many consumers on their own threads, and an output is driven by
 * exactly one present loop.
 */
class PH_API PhOutputResource : public PhResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhOutputResource();
  ~PhOutputResource() override;

  // Build the device this asset describes, combining what the project says
  // (this object's properties) with what this machine says (`binding`).
  //
  // Must not touch the window system or the device: PhOutputServer calls
  // open() on the main thread afterwards.
  virtual std::unique_ptr<PhOutputTarget>
  createTarget(const PhOutputBinding &binding) = 0;

  // Whether this takes over a screen. Two outputs cannot share a display --
  // a swapchain is acquired once per window per frame -- so the server refuses
  // the second one rather than opening a window that can never present.
  virtual bool occupiesDisplay() const { return false; }

  // Which screen that is, resolved to an SDL_DisplayID *now*. 0 means the
  // primary one, which is also the answer when the screen this device names is
  // not attached. Devices that take no screen leave it at 0 and are never
  // asked.
  //
  // Resolved on demand rather than stored: a display id is only valid within
  // the run that reads it, so the device names a screen and the number is
  // derived each time it is needed.
  virtual uint32_t occupiedDisplay() const { return 0; }

  // The raster this device runs at. A canvas sent to it is fitted into it by
  // the compositor, and is never resized to it: the canvas is the resolution
  // the content was authored at.
  virtual PhVector2i defaultResolution() const { return {1920, 1080}; }

  // The machine of the show this device is on, where several play it
  // (PhShowGroup): the others leave it alone. Empty: every one has it.
  std::string machine() const;
  void setMachine(const std::string &machine);
  // The names there are, for a dropdown.
  std::string machineOptions() const;

  // Which mix this device carries, for targets that take sound. Empty means
  // the master mix -- what the speakers get.
  //
  // On the device and not on the output component because a target has one
  // audio stream: two canvases composited into one stream cannot each name a
  // bus, and when they could, whichever happened to be built first silently
  // won.
  void setAudioBus(const std::string &bus);
  const std::string &audioBus() const;

  // A timecode device (an LTC Reader, Art-Net Timecode) whose code each frame
  // carries, where the device's signal keeps one: NDI's frame timecode, RP 188
  // on SDI. Null: none.
  PhRef<PhSensorSourceResource> timecode() const;
  void setTimecode(PhRef<PhSensorSourceResource> device);
  // Its Timecode sensor, for the target. Any thread.
  std::shared_ptr<PhSensorOf<PhTimecodeFrame>> timecodeSource() const;

  // What the signal carries: SDR, or HDR as PQ or HLG on BT.2020 (see
  // PhOutputColor). On the device, like its video mode, because it is a
  // property of the wire: the scenes shown on it may be SDR or HDR, and are
  // converted to it. A device that cannot carry HDR -- a stream, a shared
  // texture -- sends SDR whatever this says.
  PhOutputColor outputColor() const;
  void setOutputColor(PhOutputColor color);
  bool outputIsHdr() const;

  // What an HDR signal declares besides its EOTF: the mastering display (SMPTE
  // ST 2086) and the content's light levels (CTA-861.3), for receivers that
  // tone-map by them. One property each, so the panel can show them.
  PhHdrMetadata hdrMetadata() const;
  void setHdrMetadata(const PhHdrMetadata &metadata);
  PhHdrMasteringDisplay hdrMasteringDisplay() const;
  void setHdrMasteringDisplay(PhHdrMasteringDisplay display);
  float hdrMaxMasteringLuminance() const;
  void setHdrMaxMasteringLuminance(float luminance);
  float hdrMinMasteringLuminance() const;
  void setHdrMinMasteringLuminance(float luminance);
  float hdrMaxContentLightLevel() const;
  void setHdrMaxContentLightLevel(float level);
  float hdrMaxFrameAverageLightLevel() const;
  void setHdrMaxFrameAverageLightLevel(float level);

protected:
  // Anything a live target was built from has changed, so it has to be built
  // again. Subclass setters call this; the server notices at the next sync.
  void invalidateTarget();
};
