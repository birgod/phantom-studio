#pragma once

#include "output/PhOutputTarget.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

/**
 * @brief An output with no surface of its own: a network stream, an encoder
 *
 * Such a target composites its layers into an offscreen RGBA8 texture, reads
 * that back and sends the pixels -- with the sound of its audio bus -- on a
 * sender thread (PhOutputSender), never on the thread that composites. NDI,
 * WebRTC and the streaming protocols all do exactly this; what differs is only
 * what happens to the pixels and the samples, which is what a subclass writes.
 *
 * The readback is borrowed, not copied: sendVideo() reads the transfer buffer
 * the GPU wrote into, and the slot goes back once it returns. A sender that
 * falls behind holds slots, and then frames are skipped before they are even
 * composited.
 *
 * Because composited pictures are read back, crop, placement and edge blend
 * are already applied to what leaves the machine, as they are on a screen.
 *
 * A subclass whose signal can carry HDR says so with carriesHdr(); then, when
 * outputColor() asks for PQ or HLG, frames are composited for that signal
 * into a 10-bit surface and signalColor() reports it. Otherwise everything
 * goes out SDR.
 *
 * ⚠️ A subclass calls close() in its own destructor: closing calls back into
 * closeOutput(), which belongs to the subclass.
 */
class PH_API PhReadbackOutputTarget : public PhOutputTarget {
public:
  ~PhReadbackOutputTarget() override;

  // Carries audio; composited on the output worker.
  PhOutputTargetCaps caps() const override;
  bool open() final;
  void close() final;
  void present(PhOutputCompositor &compositor,
               const std::vector<PhOutputFeed> &layers) final;
  void setFrameRate(PhFrameRatio ratio) final;
  void setAudioTap(PhAudioTap *tap) final;

protected:
  // `threadName` shows in a debugger; `width` x `height` is the size frames
  // are composited at; `frameRate` is assumed until the scene says otherwise.
  PhReadbackOutputTarget(std::string threadName, int width, int height,
                         PhFrameRatio frameRate = {30, 1});

  // Main thread, at open, before the sender starts. False keeps the target
  // closed; the subclass logs why.
  virtual bool openOutput() = 0;
  // Main thread, at close, once the sender thread has stopped.
  virtual void closeOutput() = 0;
  // Main thread, at open, right after openOutput() succeeded: whether the
  // signal as opened can carry HDR. Asked only when outputColor() is HDR.
  virtual bool carriesHdr() const { return false; }
  // Sender thread: one composited frame, valid until this returns. Packed
  // RGBA8 (stride width * 4) for SDR; when signalColor() is HDR, packed
  // RGB10A2 words (R in the low ten bits, PhGpuTextureFormat::RGB10A2) in
  // that space, same stride. May block -- that is what the thread is for.
  virtual void sendVideo(const uint8_t *pixels, int width, int height) = 0;
  // Sender thread, on every wake-up there is sound: interleaved float as the
  // bus has it. The default drops it.
  virtual void sendAudio(const float *interleaved, int frames, int channels,
                         int sampleRate);
  // Whether anything takes pictures now (a viewer, a receiver). While false
  // nothing is composited or read back. Same thread as present().
  virtual bool wanted() const { return true; }

  int width() const { return _width; }
  int height() const { return _height; }
  bool isOpen() const;
  // The rate frames arrive at, as last told. Any thread.
  PhFrameRatio frameRate() const;
  // Seconds since open() on the steady clock: a timeline for timestamps.
  double secondsSinceOpen() const;
  // Frames since open() that were never handed to sendVideo(), because it was
  // still busy with earlier ones. Any thread.
  uint64_t droppedFrames() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
  int _width;
  int _height;
};
