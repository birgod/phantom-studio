#pragma once

#include "reflection/PhApi.hpp"

#include <memory>

struct SDL_GPUCommandBuffer;
struct SDL_GPUDevice;
struct SDL_GPUFence;

// How busy the engine keeps the GPU, for as long as somebody asks: a Watch.
//
// An estimate. SDL has no way to ask a GPU when it began something, so every
// submission is waited for on a thread of the meter's own, and is taken to
// have run from when the one before it ended, or from when it was submitted if
// that is later. The rest of the machine's work -- the editor's own window,
// other programs -- is not in it, but makes ours look longer; and a GPU with
// little to do runs at a lower clock, which does so too.
//
// What goes to a window is left out: it waits for the display, and does next
// to nothing.
class PH_API PhGpuMeter {
public:
  class PH_API Watch {
  public:
    Watch();
    ~Watch();
    Watch(const Watch &) = delete;
    Watch &operator=(const Watch &) = delete;
  };
  static bool isWatched();

  // The part of the last second the GPU worked for the engine, 0 to 1. Less
  // than 0 while nobody watches.
  static float load();

  // ── For what submits (engine/src/gpu) ────────────────────────────────────
  //
  // As SDL's own, and counted. The GPU's time goes to the step under way on
  // this thread as well (PhStepProfile::gpuShare).
  static bool submit(const std::shared_ptr<SDL_GPUDevice> &device,
                     SDL_GPUCommandBuffer *commands);
  static SDL_GPUFence *
  submitWithFence(const std::shared_ptr<SDL_GPUDevice> &device,
                  SDL_GPUCommandBuffer *commands);
  // Waits until nothing is waited for: before a device goes.
  static void drain();
};
