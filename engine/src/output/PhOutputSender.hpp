#pragma once

#include "reflection/PhApi.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

/**
 * @brief The thread an output sends its frames on
 *
 * A device that takes pictures paces whoever hands it one. NDI's clocked sender
 * sleeps until the frame is due (measured: 16.15 ms per frame at its declared
 * 60 fps) and DeckLink's synchronous display blocks on the card's own clock
 * (measured: 3–7 ms). Both used to be called from the main thread — the one
 * thread that also runs the editor's UI, the engine's update, and every other
 * output in turn — so the application ran at the slowest device's frame rate
 * and two outputs added up.
 *
 * The blocking half moves here. The main thread keeps what needs the GPU device
 * (compositing and the read-back) and leaves the pixels for this thread to
 * send.
 *
 * **Newest wins.** A frame that arrives while an older one is still waiting
 * replaces it. An output wants the most recent picture, not every picture: a
 * queue would add latency and still have to drop something in the end.
 *
 * **The tick runs whether or not a frame arrives**, because sound does not stop
 * when the picture stands still. Draining audio from the same thread that sends
 * video is also what keeps the two on one clock.
 *
 * **Frames are borrowed, not owned.** They stay in the GPU transfer buffer they
 * were read back into and this carries only the pointer, so an 8 MB copy that
 * used to be paid on the main thread is not paid anywhere at all. The price is
 * bookkeeping: every frame has to be given back (collectReleased), and a device
 * that falls behind holds slots the next read-back needs.
 */
class PH_API PhOutputSender {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  // Send one frame. Runs on the sender thread and is expected to block: being
  // blocked here rather than on the main thread is the whole point.
  using FrameFn =
      std::function<void(const uint8_t *pixels, int width, int height)>;
  // Runs on every wake-up, frame or no frame. Audio goes here.
  using TickFn = std::function<void()>;

  PhOutputSender();
  ~PhOutputSender(); // stops and joins

  PhOutputSender(const PhOutputSender &) = delete;
  PhOutputSender &operator=(const PhOutputSender &) = delete;

  // Run the sending on a thread of our own. For a device that has to be told
  // when to take a frame: NDI's sender, DeckLink's synchronous display.
  //
  // The alternative is a device that has its own clock and asks (DeckLink's
  // scheduled playback, whose completion callback runs on the driver's thread).
  // Such a target skips start() entirely and calls takeLatest() from that
  // thread — the buffer handling below is the same either way, which is the
  // reason both live here.
  //
  // `name` shows up in a debugger's thread list. Idempotent.
  void start(const std::string &name, FrameFn onFrame, TickFn onTick);
  // Waits for the thread, so everything the callbacks touch is free to go
  // afterwards. Call it before releasing the device.
  void stop();
  bool isRunning() const;

  // ── Frames (the thread that owns the GPU) ─────────────────────────────────
  //
  // Hand over a frame the GPU read back, borrowed rather than copied: `pixels`
  // belongs to the texture that read it, and `slot` is how it gets it back.
  // Newest wins, so a frame still waiting is released and replaced.
  void submit(const uint8_t *pixels, int width, int height, uint32_t slot);

  // Slots the consumer has finished with, for the owner to give back. Drained
  // here rather than released where the pixels were read, because undoing a GPU
  // mapping belongs on the thread that made it.
  void collectReleased(const std::function<void(uint32_t)> &release);

  // The newest frame, for a device that asks rather than being told (a hardware
  // clock's completion callback). Null when nothing new has arrived since the
  // last call, which means the caller should repeat what it already has: a
  // genlocked output owes the wire a frame every period, and skipping one is
  // worse than showing the last one twice.
  //
  // The pixels stay valid until the next call. Any thread.
  // `changed`, when supplied, reports whether this call advanced to a newly
  // submitted frame. Pull-style devices can then avoid re-converting or
  // copying the same pixels when their wire clock is faster than the source.
  const uint8_t *takeLatest(int &width, int &height, bool *changed = nullptr);

  // Run `fn` with the sender thread held outside its callbacks, for swapping
  // something they read (an audio tap). Waits for a send in progress.
  void withSenderParked(const std::function<void()> &fn);

  // Frames replaced before they could be sent, i.e. how far the device is
  // behind what the scene produces. Diagnostic only.
  uint64_t droppedFrames() const;
};
