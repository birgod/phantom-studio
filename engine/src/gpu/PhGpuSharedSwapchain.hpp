#pragma once

#include "gpu/PhGpuTexture.hpp"
#include "reflection/PhApi.hpp"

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

class PhGpuDevice;

// The producer's half of a shared swapchain, as the engine's device has it:
// the textures opened, and the one picture that may be on its way to being
// drawn. Whoever draws for a consumer on another device holds one of these --
// a scene's runtime for a view, a preview for the panel that shows it.
//
//   writer.bind(swapchain, device);        // opens the textures, once
//   writer.publish();                      // the last picture, if it is done
//   if (PhGpuTexture *target = writer.begin()) {
//     ... draw into *target, ending in copyFrom() or submitWrite() ...
//     writer.commit(frameIndex);           // or cancel()
//   }
//
// One thread at a time, and bind() and whatever draws under the GPU lock.
class PH_API PhGpuSharedSwapchainWriter {
public:
  PhGpuSharedSwapchainWriter();
  ~PhGpuSharedSwapchainWriter();

  PhGpuSharedSwapchainWriter(const PhGpuSharedSwapchainWriter &) = delete;
  PhGpuSharedSwapchainWriter &
  operator=(const PhGpuSharedSwapchainWriter &) = delete;

  // Draw for `swapchain` from now on: opens its textures on `device`, and
  // lets go of the ones opened before -- along with any picture still being
  // drawn into them, which is nobody's to show. Nothing happens when it is
  // the swapchain already bound; null unbinds.
  //
  // False when the device cannot open them (another adapter than the
  // consumer's, a driver without the support). The swapchain is then marked
  // rejected, and so is every later one bound here: they come from the same
  // consumer on the same device, and would fare no better.
  bool bind(std::shared_ptr<PhGpuSharedSwapchain> swapchain,
            PhGpuDevice &device);
  // Draw for nobody: lets go of the textures, and of the swapchain.
  void release();
  const std::shared_ptr<PhGpuSharedSwapchain> &swapchain() const;
  // The bound swapchain's textures are open and can be drawn into.
  bool isOpen() const;

  // A texture to draw the next picture into. Null while the last one is still
  // being drawn, or when the consumer holds every other: draw nothing then.
  PhGpuTexture *begin();
  // The texture begin() gave was drawn (its commands are submitted): it is
  // published, as picture `frameIndex`, once the GPU has finished it.
  void commit(uint64_t frameIndex);
  // It was not drawn after all.
  void cancel();

  // A committed picture has not been published yet.
  bool isPending() const;
  // Publish the committed picture if the GPU has finished drawing it, waiting
  // for that when `wait` is set. True when it was published by this call.
  bool publish(bool wait = false);
  // The frame index of the picture last published.
  uint64_t publishedFrameIndex() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
