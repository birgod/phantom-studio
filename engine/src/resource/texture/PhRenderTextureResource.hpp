#pragma once

#include "core/PhColor.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhPostProcessChain.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <memory>
#include <stop_token>

class PhGpuCommandBuffer;
class PhLensWarp;
class PhStereoPicture;
class PhUvPicture;

// Format of the colour target: what samplers read and what the post-process
// chain resolves into. The scene itself always renders in
// PhPostProcessChain::HdrFormat; this only decides how much of that precision
// survives tone mapping.
enum class PhRenderTextureFormat : uint8_t { RGBA8, RGBA16F, RGBA32F };

/**
 * @brief GPU render target texture usable as a camera or canvas target
 *
 * Like Unity's RenderTexture / UE's Render Target. The color target lives in
 * the PhTextureResource base (ColorTarget|Sampler) so it can be sampled by
 * materials and sprites. A 3D camera with this assigned as its targetTexture
 * renders into it each frame; a 2D canvas copies its frame into it. The scene
 * and depth targets only a camera needs are built on first use.
 */
class PH_API PhRenderTextureResource : public PhTextureResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRenderTextureResource();
  ~PhRenderTextureResource() override;

  PhRenderTextureResource(const PhRenderTextureResource &) = delete;
  PhRenderTextureResource &operator=(const PhRenderTextureResource &) = delete;
  PhRenderTextureResource(PhRenderTextureResource &&) = delete;
  PhRenderTextureResource &operator=(PhRenderTextureResource &&) = delete;

  void setWidth(int width);
  int width() const;

  void setHeight(int height);
  int height() const;

  void setSize(int width, int height);

  void setFormat(PhRenderTextureFormat format);
  PhRenderTextureFormat format() const;

  void setClearColor(const PhColor &color);
  PhColor clearColor() const;

  // A full mip chain on the colour target, refilled after every frame written
  // into it, so a surface showing it smaller than it is filters it down
  // instead of skipping texels.
  void setMipmaps(bool enabled);
  bool mipmaps() const;

  // The setters above only record what is asked for: they are called from the
  // editor while a camera may be rendering into the targets on another thread.
  // This rebuilds whichever targets no longer match. Call it under
  // PhGpuServer::renderMutex(), once at the start of a frame that renders into
  // or reads the targets, and before fetching any of them -- they stay as they
  // are for the rest of it.
  void syncTargets();

  // Color target == base gpuTexture(): the display image, what samplers
  // read. Written by the post-process chain, not by the scene. Its size is the
  // one in effect, which trails width()/height() until the next sync.
  PhGpuTexture *colorTarget() const;
  PhGpuTexture *depthTarget() const;

  // HDR target the scene actually renders into, before exposure and tone
  // mapping. Single-sampled, so a single-sampled depth buffer is one the
  // overlay pass can share; a multisampled scene pass resolves into it.
  PhGpuTexture *sceneTarget() const;

  // What a camera whose lens bends uses between the scene and the scene target,
  // kept with the targets it feeds. Built on first use; released when a camera
  // no longer needs it.
  PhLensWarp &lensWarp();
  void releaseLensWarp();
  // The same for the two eyes of a camera that has them.
  PhStereoPicture &stereoPicture();
  void releaseStereoPicture();
  // And for a UV camera.
  PhUvPicture &uvPicture();

  // Multisampling of the scene pass, asked for by the camera rendering into
  // this before the frame's syncTargets(), like the other settings. Not a
  // property: it is the camera's to decide. A count the device cannot do falls
  // back to the most it can below it.
  void setSampleCount(PhGpuSampleCount count);
  // What the targets are built to: Count1 unless the multisampled pair exists.
  PhGpuSampleCount sampleCount() const;
  // The multisampled colour and depth the scene pass draws into before its
  // colour is resolved into the scene target. Null while single-sampled; built
  // alongside the scene target, so fetch that first.
  PhGpuTexture *msaaSceneTarget() const;
  PhGpuTexture *msaaDepthTarget() const;
  // What the scene target is cleared to: the clear colour, linearized for it.
  PhColor sceneClearColor() const;

  // Run exposure / tone mapping / FXAA from the scene target into the color
  // target. Must be called outside a render pass.
  bool postProcess(PhGpuCommandBuffer &cb);
  // Refill the colour target's mip chain from what was just written into it;
  // nothing without mipmaps. Call outside a render pass, once the frame is
  // complete -- after any overlay drawn onto it: this is what tells of a new
  // picture (isDrawnAnew).
  void generateMipmaps(PhGpuCommandBuffer &cb);
  PhPostProcessChain &postProcessChain();

  bool isSelfEnabled() const override;
  void prepareGpuResources() override;
  // Rewritten on the GPU by a camera or canvas, on their clock rather than
  // that of the scene showing it, so it may change every frame.
  bool isLive() const override { return true; }
  bool isDrawnAnew() const override;

  // Live preview / CPU consumers: read the color target back to an RGBA8 CPU
  // image (synchronous GPU download, serialized with scene rendering). Null
  // until the target exists. Whatever a camera last rendered into it; a float
  // target is clamped and quantized on the way.
  std::shared_ptr<const PhImage> acquireImage() const override;
  // Null as well once `stop` is asked for while it waits its turn on the GPU.
  // ⚠️ For a thread that whoever holds PhGpuServer::renderMutex() may join, as
  // a scene does its components' from updateContent: the other waits forever.
  std::shared_ptr<const PhImage> acquireImage(std::stop_token stop) const;

protected:
  void onEnable() override;
  void onDisable() override;

private:
  void buildTargets();
};
