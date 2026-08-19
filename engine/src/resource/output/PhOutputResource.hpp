#pragma once

#include "PhApi.hpp"
#include "PhGpuTexture.hpp"
#include "PhOutputBinding.hpp"
#include "PhResource.hpp"
#include "PhVector.hpp"
#include <cstdint>
#include <memory>
#include <string>

class PhOutputTarget;

/**
 * @brief An asset that a picture leaves the machine through
 *
 * The mirror of PhMediaResource. Both are how this engine references a device:
 * through PhResourceRef, the property panel's picker and asset serialization.
 * PhMediaResource opens to something that *produces* frames; this opens to
 * something that *takes* them, and PhOutputComponent2d points at one the way a
 * media player points at a movie.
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

  // An output device is authored in the project, so its asset is reflected
  // instance data (.res) like any other internally created resource.
  //
  // Declared on the base and resolved through getTypeInfo(), so it restores the
  // *most derived* type's properties -- a plugin's device kind is saved and
  // loaded without writing this again. ⚠️ It is not automatic: nothing calls
  // loadInstanceData for a type that does not ask, and a device that does not
  // ask saves perfectly well and comes back with its defaults.
  bool loadSource(const std::string &path) override;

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

  // What a new output node showing this device should be sized to. A device
  // has a resolution it is happiest at, so the common case needs no typing.
  virtual PhVector2i defaultResolution() const { return {1920, 1080}; }

  // The pixel layout the output surface is drawn in. **Not a conversion
  // setting**: choosing the one the device already speaks is what lets the
  // read-back bytes go straight out, so the device is what has to answer it --
  // a capture card wants BGRA and a stream wants RGBA, and neither is a
  // decision anyone should be asked to make.
  virtual PhGpuTextureFormat surfaceFormat() const {
    return PhGpuTextureFormat::RGBA8;
  }

  // Which mix this device carries, for targets that take sound. Empty means
  // the master mix -- what the speakers get.
  //
  // On the device and not on the output node because a target has one audio
  // stream: two nodes composited into one stream cannot each name a bus, and
  // when they could, whichever happened to be built first silently won.
  void setAudioBus(const std::string &bus);
  const std::string &getAudioBus() const;

protected:
  // Anything a live target was built from has changed, so it has to be built
  // again. Subclass setters call this; the server notices at the next sync.
  void invalidateTarget();
};
