#pragma once

#include "PhApi.hpp"
#include "PhGpuTexture.hpp"
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

// A handful of textures one side draws and another shows, across two GPU
// devices, with no copy between them.
//
// The side that shows the pictures (the consumer -- an editor view on Qt's
// device) makes the textures and hands them over as external textures; the
// side that draws (the producer -- the scene's runtime, on the engine's
// device) opens them and draws into one after another. This class is what the
// two agree through: which texture is whose at any moment.
//
// ⚠️ That agreement is the whole of the protection. Two devices do not order
// their work against each other, so nothing in the GPU stops one from reading
// a texture the other is half way through writing. It is kept from happening
// here instead: a texture is the producer's until the work that drew it has
// run (PhGpuTexture::writeFinished) and only then published; it is the
// consumer's from when it takes it until a frame after it has stopped showing
// it, when the last frame that sampled it has certainly left its GPU queue.
//
// Four textures is what that takes without either side ever waiting for the
// other: one shown, one that just stopped being shown, one published and not
// yet taken, one being drawn.
//
// Any thread. The producer's calls belong to one thread at a time and so do
// the consumer's, but the two may be different threads.
class PH_API PhGpuSharedSwapchain {
public:
  static constexpr uint32_t kTextureCount = 4;

  struct Desc {
    uint32_t width = 0;
    uint32_t height = 0;
    PhGpuTextureFormat format = PhGpuTextureFormat::RGBA8;
    // What the textures were made to allow, as the producer has to describe
    // them when it opens them.
    PhGpuTextureUsage usage =
        PhGpuTextureUsage::Sampler | PhGpuTextureUsage::ColorTarget;
    std::vector<PhGpuExternalTexture> textures;
  };

  // `release` runs when the last reference goes, from whichever thread drops
  // it: where the consumer closes the handles in `desc`. They have to stay
  // open until then, since the producer opens them whenever it gets to it.
  explicit PhGpuSharedSwapchain(Desc desc, std::function<void()> release = {});
  ~PhGpuSharedSwapchain();

  PhGpuSharedSwapchain(const PhGpuSharedSwapchain &) = delete;
  PhGpuSharedSwapchain &operator=(const PhGpuSharedSwapchain &) = delete;

  const Desc &desc() const;
  uint32_t textureCount() const;

  // --- The producer ---

  // A texture to draw the next picture into, or -1 when every one is spoken
  // for (the consumer has stopped taking them -- a hidden view). Skipping the
  // frame is the answer then, not waiting.
  int acquireForWrite();
  // Give back a texture that was not drawn after all.
  void cancelWrite(int index);
  // The picture in `index` is whole: the consumer may take it. A picture
  // published earlier and never taken is dropped for it.
  void publish(int index, uint64_t frameIndex);
  // The producer cannot open these textures at all -- another adapter, a
  // driver without the support. The consumer should stop offering them.
  void reject();

  // --- The consumer ---

  struct Shown {
    // The texture to show, or -1 when nothing has been published yet.
    int index = -1;
    uint64_t frameIndex = 0;
    // It is not the one the last call returned.
    bool changed = false;
  };
  // Call once per frame the consumer draws: takes the newest published
  // picture if there is one, and otherwise keeps the one being shown.
  Shown acquireForRead();
  bool rejected() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
