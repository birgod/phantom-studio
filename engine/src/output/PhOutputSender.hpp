#pragma once

#include "PhApi.hpp"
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

  // ── Frames (main thread) ──────────────────────────────────────────────────
  //
  // The buffer the next read-back should write into. Null means the sender is
  // still busy with the frames it has, which is a reason to skip this one
  // rather than to wait for it.
  //
  // The buffer handed out *last* time is the one this read-back completes (that
  // is what a pipelined download does), so that one is what publishReadback()
  // sends.
  uint8_t *acquireReadbackBuffer(size_t bytes);
  void publishReadback(int width, int height);

  // ── Frames (a consumer with its own clock) ────────────────────────────────
  //
  // The newest frame, for a device that asks rather than being told. Null when
  // nothing new has arrived since the last call, which means the caller should
  // repeat what it already has: a genlocked output owes the wire a frame every
  // period, and skipping one is worse than showing the last one twice.
  //
  // The pixels stay valid until the next call. Any thread.
  const uint8_t *takeLatest(int &width, int &height);

  // Run `fn` with the sender thread held outside its callbacks, for swapping
  // something they read (an audio tap). Waits for a send in progress.
  void withSenderParked(const std::function<void()> &fn);

  // Frames replaced before they could be sent, i.e. how far the device is
  // behind what the scene produces. Diagnostic only.
  uint64_t droppedFrames() const;
};
