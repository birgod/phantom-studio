#include "PhCompositeWindow.hpp"
#include "PhByteArray.hpp"
#include "PhEngine.hpp"
#include "PhGpuBuffer.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuPipeline.hpp"
#include "PhGpuSampler.hpp"
#include "PhGpuServer.hpp"
#include "PhGpuShader.hpp"
#include "PhGpuTexture.hpp"
#include "PhWindow.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <atomic>
#include <cstring>

namespace {
// Watched by an SDL event filter (runs on the event-pumping thread) to flag a
// close request for one window without owning the event loop.
struct CloseWatch {
  SDL_WindowID windowId = 0;
  std::atomic<bool> requested{false};
};

bool eventWatch(void *userdata, SDL_Event *event) {
  auto *watch = static_cast<CloseWatch *>(userdata);
  if (event->type == SDL_EVENT_WINDOW_CLOSE_REQUESTED &&
      event->window.windowID == watch->windowId)
    watch->requested.store(true, std::memory_order_relaxed);
  return true; // keep the event in the queue
}

struct BlendVertex {
  float x, y; // unit quad position in [0,1]
};

struct CropUniform {
  float crop[4]; // xy = source offset, zw = source scale (normalized)
};

struct BlendUniform {
  float widths[4]; // L, R, T, B
  float gammas[4]; // L, R, T, B
};

// Aspect-fit a source rect of aspect sw:sh into the cell [cellX,cellY,cellW,
// cellH], returning the letterboxed viewport rect.
PhGpuViewport fitViewport(int sw, int sh, int cellX, int cellY, int cellW,
                          int cellH) {
  const float srcAspect = static_cast<float>(sw) / static_cast<float>(sh);
  const float cellAspect =
      static_cast<float>(cellW) / static_cast<float>(cellH);
  int w = cellW, h = cellH;
  if (srcAspect > cellAspect)
    h = static_cast<int>(static_cast<float>(cellW) / srcAspect);
  else
    w = static_cast<int>(static_cast<float>(cellH) * srcAspect);
  PhGpuViewport vp;
  vp.x = static_cast<float>(cellX + (cellW - w) / 2);
  vp.y = static_cast<float>(cellY + (cellH - h) / 2);
  vp.w = static_cast<float>(w);
  vp.h = static_cast<float>(h);
  return vp;
}
} // namespace

struct PhCompositeWindow::Impl {
  int width = 1280;
  int height = 720;
  std::string title;
  uint32_t displayId = 0;
  bool fullscreen = false;

  PhWindow window;
  bool claimed = false;
  CloseWatch watch;

  // Edge-blend present pipeline (lazily built once the swapchain format known).
  std::unique_ptr<PhGpuShader> shader;
  std::unique_ptr<PhGpuBuffer> vb;
  std::unique_ptr<PhGpuBuffer> ib;
  std::unique_ptr<PhGpuPipeline> pipeline;
  std::unique_ptr<PhGpuSampler> sampler;

  bool ensurePipeline(PhGpuDevice *device, PhGpuTextureFormat swapchainFormat) {
    if (pipeline)
      return true;

    auto sh = device->newShader();
    if (!sh->loadVertexBytecodeFromFile("exe://shader/edge_blend.vert.spv") ||
        !sh->loadFragmentBytecodeFromFile("exe://shader/edge_blend.frag.spv"))
      return false;
    sh->setVertexUniformBufferCount(1);
    sh->setFragmentSamplerCount(1);
    sh->setFragmentUniformBufferCount(1);
    if (!sh->create() || !sh->isValid())
      return false;

    PhGpuGraphicsPipelineDesc desc;
    desc.shader = sh.get();
    desc.topology = PhGpuPrimitiveTopology::TriangleList;

    PhGpuVertexAttribute posAttr;
    posAttr.location = 0;
    posAttr.binding = 0;
    posAttr.format = PhGpuVertexFormat::Float2;
    posAttr.offset = 0;
    desc.vertexAttributes.push_back(posAttr);

    PhGpuVertexBinding vbind;
    vbind.binding = 0;
    vbind.stride = sizeof(BlendVertex);
    vbind.inputRate = PhGpuVertexInputRate::Vertex;
    desc.vertexBindings.push_back(vbind);

    desc.colorAttachmentFormats.push_back(swapchainFormat);
    desc.sampleCount = PhGpuSampleCount::Count1; // swapchain is single-sample
    desc.depthTestEnable = false;
    desc.depthWriteEnable = false;
    desc.depthAttachmentFormat = PhGpuTextureFormat::Unknown;
    // Additive over the black clear: where edge-blended layers overlap their
    // ramps sum like overlapping projector light (no dark overwrite seam).
    // Non-overlapping cells are unaffected (layer + black = layer).
    desc.blendEnable = true;
    desc.srcColorBlendFactor = PhGpuBlendFactor::One;
    desc.dstColorBlendFactor = PhGpuBlendFactor::One;
    desc.colorBlendOp = PhGpuBlendOp::Add;
    desc.srcAlphaBlendFactor = PhGpuBlendFactor::One;
    desc.dstAlphaBlendFactor = PhGpuBlendFactor::One;
    desc.alphaBlendOp = PhGpuBlendOp::Add;

    auto pipe = device->newPipeline();
    pipe->setDescriptor(desc);
    if (!pipe->create())
      return false;

    BlendVertex verts[4] = {
        {0.0f, 0.0f}, // top-left
        {1.0f, 0.0f}, // top-right
        {1.0f, 1.0f}, // bottom-right
        {0.0f, 1.0f}, // bottom-left
    };
    auto vertBuf = device->newBuffer();
    vertBuf->setType(PhGpuBufferType::Vertex);
    vertBuf->setUsage(PhGpuBufferUsage::Static);
    vertBuf->setSize(sizeof(verts));
    if (!vertBuf->create())
      return false;
    vertBuf->update(
        PhByteArray(reinterpret_cast<const uint8_t *>(verts), sizeof(verts)));

    uint16_t indices[6] = {0, 1, 2, 0, 2, 3};
    auto idxBuf = device->newBuffer();
    idxBuf->setType(PhGpuBufferType::Index);
    idxBuf->setUsage(PhGpuBufferUsage::Static);
    idxBuf->setSize(sizeof(indices));
    if (!idxBuf->create())
      return false;
    idxBuf->update(PhByteArray(reinterpret_cast<const uint8_t *>(indices),
                               sizeof(indices)));

    auto smp = device->newSampler();
    smp->setMinFilter(PhGpuSamplerFilter::Linear);
    smp->setMagFilter(PhGpuSamplerFilter::Linear);
    smp->setAddressModeU(PhGpuSamplerAddressMode::ClampToEdge);
    smp->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
    smp->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
    if (!smp->create())
      return false;

    shader = std::move(sh);
    vb = std::move(vertBuf);
    ib = std::move(idxBuf);
    pipeline = std::move(pipe);
    sampler = std::move(smp);
    return true;
  }
};

PhCompositeWindow::PhCompositeWindow(int width, int height,
                                     const std::string &title)
    : _impl(std::make_unique<Impl>()) {
  _impl->width = width > 0 ? width : 1280;
  _impl->height = height > 0 ? height : 720;
  _impl->title = title.empty() ? "Phantom Output" : title;
}

PhCompositeWindow::~PhCompositeWindow() { close(); }

void PhCompositeWindow::setTargetDisplay(uint32_t displayId) {
  _impl->displayId = displayId;
}

void PhCompositeWindow::setFullscreen(bool fullscreen) {
  _impl->fullscreen = fullscreen;
}

bool PhCompositeWindow::open() {
  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;

  _impl->window.create(_impl->width, _impl->height, _impl->title, false);
  if (!_impl->window.isValid())
    return false;
  _impl->watch.windowId =
      SDL_GetWindowID(static_cast<SDL_Window *>(_impl->window.nativeWindow()));

  if (_impl->displayId != 0)
    _impl->window.moveToDisplay(_impl->displayId);
  if (_impl->fullscreen)
    _impl->window.setFullscreen(true);

  auto *device = gs->getDevice();
  if (!device->claimWindow(_impl->window.nativeWindow())) {
    _impl->window.destroy();
    return false;
  }
  _impl->claimed = true;

  // Decouple this output's present from the display refresh so its vsync
  // cadence doesn't beat against the scene render rate (periodic hitches).
  // Mailbox (tear-free triple buffer) preferred; fall back to Immediate, else
  // vsync.
  if (!device->setSwapchainPresentMode(_impl->window.nativeWindow(),
                                       PhGpuDevice::PresentMode::Mailbox))
    device->setSwapchainPresentMode(_impl->window.nativeWindow(),
                                    PhGpuDevice::PresentMode::Immediate);
  SDL_AddEventWatch(eventWatch, &_impl->watch);
  return true;
}

void PhCompositeWindow::close() {
  if (!_impl)
    return;
  SDL_RemoveEventWatch(eventWatch, &_impl->watch);
  // GPU resources must be released before the window/device is torn down.
  _impl->pipeline.reset();
  _impl->shader.reset();
  _impl->vb.reset();
  _impl->ib.reset();
  _impl->sampler.reset();
  if (_impl->claimed) {
    if (auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
        gs && gs->getDevice())
      gs->getDevice()->releaseWindow(_impl->window.nativeWindow());
    _impl->claimed = false;
  }
  _impl->window.destroy();
}

bool PhCompositeWindow::closeRequested() const {
  return _impl->watch.requested.load(std::memory_order_relaxed);
}

void PhCompositeWindow::present(const std::vector<PhCompositeLayer> &layers) {
  if (!_impl->claimed)
    return;
  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return;
  auto *device = gs->getDevice();
  auto cb = device->acquireCommandBuffer();
  if (!cb || !cb->isValid())
    return;

  PhGpuTexture swapchain;
  uint32_t sw = 0, sh = 0;
  if (!cb->acquireSwapchainTexture(_impl->window.nativeWindow(), swapchain, sw,
                                   sh, /*wait=*/false))
    return; // nothing to present this frame (e.g. minimized)

  if (!_impl->ensurePipeline(
          device, device->getSwapchainTextureFormat(_impl->window.nativeWindow())))
    return;

  // One render pass: clear the window once, then draw each layer into its own
  // aspect-fit viewport cell with crop + edge-blend applied in the shader.
  PhGpuColorTargetInfo color;
  color.texture = &swapchain;
  color.clearColor = PhColor{0.0f, 0.0f, 0.0f, 1.0f};
  color.clear = true;
  color.store = true;
  if (!cb->beginRenderPass(&color, 1))
    return;

  cb->bindGraphicsPipeline(*_impl->pipeline);
  cb->bindVertexBuffer(0, *_impl->vb, 0);
  cb->bindIndexBuffer(*_impl->ib, 0, true);

  for (const auto &l : layers) {
    if (!l.texture || !l.texture->isValid())
      continue;
    const int tw = static_cast<int>(l.texture->width());
    const int th = static_cast<int>(l.texture->height());

    // Normalized crop (offset, scale); <= 0 width/height means whole source.
    float offX = l.srcX, offY = l.srcY, scaleX = l.srcW, scaleY = l.srcH;
    if (scaleX <= 0.0f) {
      offX = 0.0f;
      scaleX = 1.0f;
    }
    if (scaleY <= 0.0f) {
      offY = 0.0f;
      scaleY = 1.0f;
    }
    const int cw = static_cast<int>(scaleX * tw);
    const int ch = static_cast<int>(scaleY * th);

    // Normalized placement -> destination pixel cell in the swapchain.
    int cellX = static_cast<int>(l.dstX * sw);
    int cellY = static_cast<int>(l.dstY * sh);
    int cellW = static_cast<int>(l.dstW * sw);
    int cellH = static_cast<int>(l.dstH * sh);
    if (cellW <= 0)
      cellW = static_cast<int>(sw) - cellX;
    if (cellH <= 0)
      cellH = static_cast<int>(sh) - cellY;
    if (cw <= 0 || ch <= 0 || cellW <= 0 || cellH <= 0)
      continue;

    PhGpuViewport vp = fitViewport(cw, ch, cellX, cellY, cellW, cellH);
    cb->setViewport(vp);
    cb->setScissor(PhGpuScissor{static_cast<int32_t>(vp.x),
                                static_cast<int32_t>(vp.y),
                                static_cast<int32_t>(vp.w),
                                static_cast<int32_t>(vp.h)});

    CropUniform cu{{offX, offY, scaleX, scaleY}};
    cb->pushVertexUniformData(
        0, PhByteArray(reinterpret_cast<const uint8_t *>(&cu), sizeof(cu)));

    BlendUniform bu{{l.blend.widthL, l.blend.widthR, l.blend.widthT,
                     l.blend.widthB},
                    {l.blend.gammaL, l.blend.gammaR, l.blend.gammaT,
                     l.blend.gammaB}};
    cb->pushFragmentUniformData(
        0, PhByteArray(reinterpret_cast<const uint8_t *>(&bu), sizeof(bu)));

    cb->bindFragmentSampler(0, *l.texture, *_impl->sampler);
    cb->drawIndexed(6, 1, 0, 0, 0);
  }

  cb->endRenderPass();
  cb->submit(/*waitForIdle=*/false); // presents without stalling the device
}
