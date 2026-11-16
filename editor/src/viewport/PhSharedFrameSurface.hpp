#pragma once

#include <gpu/PhGpuSharedSwapchain.hpp>

#include <QSize>
#include <memory>

class QQuickWindow;
class QSGTexture;

// The textures a scene view shares with the engine: made on the GPU device Qt
// Quick draws with, drawn into by the scene's runtime on the engine's, and
// shown here as they are. The picture never passes through CPU memory, where
// it used to be read back on one device and uploaded again on the other.
//
// Which side may touch which texture when is PhGpuSharedSwapchain's business;
// this is the Qt half of it -- making the textures, and wrapping them for the
// scene graph.
//
// ⚠️ Direct3D 12 on Windows, Vulkan on Linux, Metal on macOS. Under any other
// renderer (OpenGL) deviceOf() is null and the view is sent pixels, as it is
// when the engine cannot open the textures (PhGpuSharedSwapchain::rejected)
// -- and when PH_SHARED_VIEW_TEXTURES=0 is in the environment, which is there
// to tell a fault in the sharing from one in what is drawn.
//
// ⚠️ They do not last alike. Direct3D 12 has one device per adapter and Metal
// one per GPU, kept alive by whoever holds it; a VkDevice is one per window,
// and goes when Qt lets go of it. So under Vulkan a surface is only any use
// in the window its device was taken from, and its textures go with that
// window's scene graph at the latest -- whoever still holds the surface then
// holds nothing that can be shown (createTexture gives null).
class PhSharedFrameSurface {
public:
  // The device a window's scene graph draws with, held on to.
  //
  // Taken on the render thread, the only one that may ask the scene graph for
  // it; used from any, since making a texture needs no more than the device.
  class Device;
  // Null when the window's renderer has no textures to share. Render thread.
  static std::shared_ptr<Device> deviceOf(QQuickWindow *window);

  // Null when the textures cannot be made. Any thread.
  static std::shared_ptr<PhSharedFrameSurface>
  create(const std::shared_ptr<Device> &device, const QSize &pixelSize);

  ~PhSharedFrameSurface();

  const QSize &size() const;
  const std::shared_ptr<PhGpuSharedSwapchain> &swapchain() const;

  // Wraps texture `index` for the scene graph. Render thread. The caller owns
  // the result, and has to let go of it before it lets go of this. With
  // `hasAlpha` the picture is blended over what is behind it, and has to
  // have been drawn premultiplied (PhPremultipliedBlit). Null when `window`
  // does not draw with the device the surface was made on.
  QSGTexture *createTexture(int index, QQuickWindow *window,
                            bool hasAlpha = false) const;

  // The engine's GPU device could not open a surface's textures. Which
  // adapter each side draws on is settled when it starts, so what one was
  // refused every one would be: create() gives none from then on.
  static void noteEngineRefused();
  static bool engineRefuses();

  // Has Qt Quick draw on the GPU the engine draws on, with a device that can
  // share. A shared texture can only be opened by the adapter it was made on,
  // so with the two on different ones -- a laptop's integrated and discrete
  // pair, a desktop with a display on each -- there would be nothing to
  // share. After the engine has its device and before the first window; a
  // renderer chosen by hand (QT_D3D_ADAPTER_INDEX, QT_VK_PHYSICAL_DEVICE_INDEX)
  // is left alone. Nothing to do under Metal, where what is shared is a
  // surface any device opens.
  static void useEngineAdapter();

private:
  PhSharedFrameSurface();
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
