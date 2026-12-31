#include "scene/composite/PhSceneCompositeRenderer.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhImage.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "render/PhShapeRenderer2d.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "scene/composite/PhLayerRenderTarget.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhCanvasLayerComponent.hpp"

#include <algorithm>
#include <cstring>

// Hover highlight: outline of the topmost layer under the mouse
static const PhColor kHoverColor{0.45f, 0.7f, 1.0f, 1.0f};
// The 3D selection outline's colour: a selection reads the same in both.
static const PhColor kSelectionColor{1.0f, 0.6f, 0.1f, 1.0f};
static constexpr float kOutlineWidth = 1.5f; // viewport px

// Uniform layouts matching sprite.vert / sprite_view.frag
struct CompositorVertUniform {
  float mvp[16];
};
struct CompositorFragUniform {
  float tint[4];
  int flags[4];
};
static_assert(sizeof(CompositorVertUniform) == 64);
static_assert(sizeof(CompositorFragUniform) == 32);

struct CompositorVertex {
  float x, y, u, v;
};
static_assert(sizeof(CompositorVertex) == 16);

// ---------------------------------------------------------------------------
// CanvasCompositor
// Draws a unit quad (0,0)-(1,1) using the sprite shader.
// Used for: black background rect, canvas texture blit.
// ---------------------------------------------------------------------------
struct CanvasCompositor {
  std::unique_ptr<PhGpuShader> shader;
  std::unique_ptr<PhGpuBuffer> vb;
  std::unique_ptr<PhGpuBuffer> ib;
  std::shared_ptr<PhGpuPipeline> pipeline;
  std::unique_ptr<PhGpuTexture> whiteTex;
  std::unique_ptr<PhGpuSampler> whiteSampler;

  bool ensurePipeline() {
    if (pipeline)
      return true;

    auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
    if (!gs || !gs->device())
      return false;
    auto *device = gs->device();

    auto sh = device->newShader();
    if (!sh->loadVertexBytecodeFromFile("exe://shader/sprite.vert.spv") ||
        !sh->loadFragmentBytecodeFromFile("exe://shader/sprite_view.frag.spv"))
      return false;
    sh->setVertexUniformBufferCount(1);
    sh->setFragmentSamplerCount(1);
    // The sprite block and the colour block (PhColorBlock2d).
    sh->setFragmentUniformBufferCount(2);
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

    PhGpuVertexAttribute uvAttr;
    uvAttr.location = 1;
    uvAttr.binding = 0;
    uvAttr.format = PhGpuVertexFormat::Float2;
    uvAttr.offset = sizeof(float) * 2;
    desc.vertexAttributes.push_back(uvAttr);

    PhGpuVertexBinding vbind;
    vbind.binding = 0;
    vbind.stride = sizeof(CompositorVertex);
    vbind.inputRate = PhGpuVertexInputRate::Vertex;
    desc.vertexBindings.push_back(vbind);

    desc.colorAttachmentFormats.push_back(PhGpuTextureFormat::RGBA8);
    desc.sampleCount = gs->msaaSampleCount();
    desc.depthTestEnable = false;
    desc.depthWriteEnable = false;
    desc.depthAttachmentFormat = PhGpuTextureFormat::Unknown;

    desc.blendEnable = true;
    desc.srcColorBlendFactor = PhGpuBlendFactor::One;
    desc.dstColorBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
    desc.colorBlendOp = PhGpuBlendOp::Add;
    desc.srcAlphaBlendFactor = PhGpuBlendFactor::One;
    desc.dstAlphaBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
    desc.alphaBlendOp = PhGpuBlendOp::Add;

    auto pipe = device->newPipeline();
    pipe->setDescriptor(desc);
    if (!pipe->create())
      return false;

    // Unit quad: same UV convention as sprite renderer
    // (0,0)=top-left, (0,1)=bottom-left in model space (Y-down model, Y-up
    // canvas)
    CompositorVertex verts[4] = {
        {0.0f, 0.0f, 0.0f, 1.0f}, // top-left
        {1.0f, 0.0f, 1.0f, 1.0f}, // top-right
        {1.0f, 1.0f, 1.0f, 0.0f}, // bottom-right
        {0.0f, 1.0f, 0.0f, 0.0f}, // bottom-left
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

    // 1x1 white fallback texture for solid-color draws
    auto wt = device->newTexture();
    wt->setType(PhGpuTextureType::Texture2D);
    wt->setFormat(PhGpuTextureFormat::RGBA8);
    wt->setUsage(PhGpuTextureUsage::Sampler);
    wt->setSize(1, 1);
    wt->setMipLevels(1);
    if (!wt->create())
      return false;

    PhImage whiteImg(1, 1, PhImage::Format::RGBA8);
    whiteImg.fill(255, 255, 255, 255);
    auto uploadCmd = device->acquireCommandBuffer();
    if (!uploadCmd)
      return false;
    wt->uploadFromImage(*uploadCmd, whiteImg);
    uploadCmd->submit();

    auto ws = device->newSampler();
    ws->setMinFilter(PhGpuSamplerFilter::Nearest);
    ws->setMagFilter(PhGpuSamplerFilter::Nearest);
    ws->setAddressModeU(PhGpuSamplerAddressMode::ClampToEdge);
    ws->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
    ws->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
    if (!ws->create())
      return false;

    shader = std::move(sh);
    vb = std::move(vertBuf);
    ib = std::move(idxBuf);
    pipeline = std::move(pipe);
    whiteTex = std::move(wt);
    whiteSampler = std::move(ws);
    return true;
  }

  // Draw a solid-colored rect using the given MVP (unit quad in model space).
  void drawSolid(PhGpuCommandBuffer &cb, const PhMatrix4f &mvp,
                 const PhColor &color) {
    if (!ensurePipeline() || !whiteTex || !whiteSampler)
      return;

    cb.bindGraphicsPipeline(*pipeline);
    cb.bindVertexBuffer(0, *vb, 0);
    cb.bindIndexBuffer(*ib, 0, true);

    CompositorVertUniform vu{};
    std::memcpy(vu.mvp, mvp.data(), sizeof(float) * 16);
    cb.pushVertexUniformData(
        0, PhByteArray(reinterpret_cast<const uint8_t *>(&vu), sizeof(vu)));

    cb.bindFragmentSampler(0, *whiteTex, *whiteSampler);

    CompositorFragUniform fu{};
    fu.tint[0] = color.r;
    fu.tint[1] = color.g;
    fu.tint[2] = color.b;
    fu.tint[3] = color.a;
    fu.flags[0] = 0; // tint only
    cb.pushFragmentUniformData(
        0, PhByteArray(reinterpret_cast<const uint8_t *>(&fu), sizeof(fu)));
    pushColorBlock(cb, phColorBlock2d(false, false));

    cb.drawIndexed(6, 1, 0, 0, 0);
  }

  static void pushColorBlock(PhGpuCommandBuffer &cb,
                             const PhColorBlock2d &block) {
    cb.pushFragmentUniformData(
        1,
        PhByteArray(reinterpret_cast<const uint8_t *>(&block), sizeof(block)));
  }

  // Draw a canvas's picture using the given MVP. `opacity` fades the result via
  // the tint alpha (the shader computes texColor * tint). The viewport is an
  // SDR picture: a canvas of linear light is toned down into it.
  void drawCanvas(PhGpuCommandBuffer &cb, const PhMatrix4f &mvp,
                  PhGpuTexture &tex, PhGpuSampler &sampler,
                  float opacity = 1.0f) {
    if (!ensurePipeline())
      return;

    cb.bindGraphicsPipeline(*pipeline);
    cb.bindVertexBuffer(0, *vb, 0);
    cb.bindIndexBuffer(*ib, 0, true);

    CompositorVertUniform vu{};
    std::memcpy(vu.mvp, mvp.data(), sizeof(float) * 16);
    cb.pushVertexUniformData(
        0, PhByteArray(reinterpret_cast<const uint8_t *>(&vu), sizeof(vu)));

    cb.bindFragmentSampler(0, tex, sampler);

    CompositorFragUniform fu{};
    fu.tint[0] = 1.0f;
    fu.tint[1] = 1.0f;
    fu.tint[2] = 1.0f;
    fu.tint[3] = opacity;
    fu.flags[0] = 1; // sample texture
    cb.pushFragmentUniformData(
        0, PhByteArray(reinterpret_cast<const uint8_t *>(&fu), sizeof(fu)));
    pushColorBlock(cb, phColorBlock2d(phHoldsLinearLight(tex.format()), false,
                                      false, /*premultiplied=*/true));

    cb.drawIndexed(6, 1, 0, 0, 0);
  }
};

// ---------------------------------------------------------------------------
// PhSceneCompositeRenderer
// ---------------------------------------------------------------------------
struct PhSceneCompositeRenderer::Impl {
  std::unique_ptr<PhGpuTexture> renderTarget;
  std::unique_ptr<PhGpuTexture> msaaTarget; // null when MSAA is unsupported
  PhImage cpuImage;
  int width = 0;
  int height = 0;
  float pixelRatio = 1.0f;
  PhColor clearColor{0.15f, 0.15f, 0.15f, 1.0f};
  CanvasCompositor compositor;
  PhPrimitiveBatch outlineBatch;
  bool pipelinedReadback = false;
  // Where the picture goes instead of being read back (setSharedTarget).
  PhGpuTexture *sharedTarget = nullptr;
  std::optional<PhMatrix4f> view;
  bool editorOverlays = true;
};

// Outline of the hover node's bounds (canvas space, world transform applied)
static void addLayerOutline(PhPrimitiveBatch &batch, const PhLayer &node,
                            const PhColor &color) {
  const PhRectf frame = node.frameRect();
  const float l = frame.min().x(), r = frame.max().x();
  const float t = frame.min().y(), b = frame.max().y();

  PhMatrix4f world = node.worldMatrix();
  auto xf = [&](float x, float y) -> PhVector3f {
    return {world(0, 0) * x + world(0, 1) * y + world(0, 3),
            world(1, 0) * x + world(1, 1) * y + world(1, 3), 0.0f};
  };
  const PhVector3f corners[4] = {xf(l, t), xf(r, t), xf(r, b), xf(l, b)};
  batch.addPolyline(corners, 4, kOutlineWidth, color, true);
}

// A viewport colour target, cleared to `clearColor` by the composite pass.
static std::unique_ptr<PhGpuTexture>
newViewportTarget(PhGpuDevice &device, int width, int height,
                  PhGpuSampleCount sampleCount, const PhColor &clearColor) {
  auto texture = device.newTexture();
  if (!texture)
    return nullptr;
  texture->setType(PhGpuTextureType::Texture2D);
  texture->setFormat(PhGpuTextureFormat::RGBA8);
  texture->setUsage(PhGpuTextureUsage::ColorTarget);
  texture->setSize(width, height);
  texture->setMipLevels(1);
  texture->setSampleCount(sampleCount);
  texture->setClearColor(clearColor);
  if (!texture->create())
    return nullptr;
  return texture;
}

PhSceneCompositeRenderer::PhSceneCompositeRenderer()
    : _impl(std::make_unique<Impl>()) {}
PhSceneCompositeRenderer::~PhSceneCompositeRenderer() = default;

void PhSceneCompositeRenderer::setSize(int width, int height,
                                       float pixelRatio) {
  _impl->pixelRatio = pixelRatio > 0.0f ? pixelRatio : 1.0f;
  if (_impl->width == width && _impl->height == height && _impl->renderTarget)
    return;

  _impl->renderTarget.reset();
  _impl->msaaTarget.reset();
  _impl->cpuImage.clear();
  _impl->width = 0;
  _impl->height = 0;

  if (width <= 0 || height <= 0)
    return;

  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return;

  auto rt = newViewportTarget(*gs->device(), width, height,
                              PhGpuSampleCount::Count1, _impl->clearColor);
  if (!rt)
    return;

  // MSAA target rendered into, then resolved to renderTarget.
  const PhGpuSampleCount sampleCount = gs->msaaSampleCount();
  std::unique_ptr<PhGpuTexture> msaa;
  if (sampleCount != PhGpuSampleCount::Count1) {
    msaa = newViewportTarget(*gs->device(), width, height, sampleCount,
                             _impl->clearColor);
    if (!msaa)
      return;
  }

  _impl->renderTarget = std::move(rt);
  _impl->msaaTarget = std::move(msaa);
  _impl->cpuImage.resize(width, height, PhImage::Format::RGBA8);
  _impl->width = width;
  _impl->height = height;
}

int PhSceneCompositeRenderer::width() const { return _impl->width; }
int PhSceneCompositeRenderer::height() const { return _impl->height; }

bool PhSceneCompositeRenderer::isReady() const {
  return _impl->renderTarget && _impl->renderTarget->isValid() &&
         _impl->cpuImage.isValid();
}

void PhSceneCompositeRenderer::setClearColor(const PhColor &c) {
  _impl->clearColor = c;

  // Only the texture the pass clears is built for the colour. With MSAA that
  // is the MSAA target, and the resolve target -- which carries the read-back
  // pipeline -- is left alone.
  auto &cleared = _impl->msaaTarget ? _impl->msaaTarget : _impl->renderTarget;
  if (!cleared || cleared->clearColor() == c)
    return;
  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return;
  if (auto texture =
          newViewportTarget(*gs->device(), _impl->width, _impl->height,
                            cleared->sampleCount(), c))
    cleared = std::move(texture);
}

void PhSceneCompositeRenderer::setPipelinedReadback(bool on) {
  _impl->pipelinedReadback = on;
}

bool PhSceneCompositeRenderer::collectReadback() {
  return _impl->renderTarget && _impl->renderTarget->collectPendingDownload();
}

bool PhSceneCompositeRenderer::hasPendingReadback() const {
  return _impl->renderTarget && _impl->renderTarget->hasPendingDownload();
}

bool PhSceneCompositeRenderer::readbackSkipped() const {
  return _impl->renderTarget && _impl->renderTarget->lastDownloadSkipped();
}

void PhSceneCompositeRenderer::setSharedTarget(PhGpuTexture *target) {
  _impl->sharedTarget = target;
}

bool PhSceneCompositeRenderer::render(PhSceneComposite &scene,
                                      std::span<PhLayer *const> selected) {
  if (!isReady())
    return false;

  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return false;

  auto commandBuffer = gs->device()->acquireCommandBuffer();
  if (!commandBuffer || !commandBuffer->isValid())
    return false;

  // Pass 1: render each canvas's content subtree into its own master texture.
  scene.renderCanvases(*commandBuffer);
  const std::vector<PhLayer *> canvases = scene.canvases();

  // What only the editor draws (a drop preview): no canvas carries it, so it
  // is drawn here, over them. Its offscreen work goes first, outside a pass.
  std::vector<PhLayer *> editorOnly;
  if (_impl->editorOverlays)
    phCollectEditorOnlyDrawLayers(scene.rootLayer(), editorOnly);
  for (auto *node : editorOnly)
    for (auto *comp : node->allComponents())
      if (comp->isEnabled())
        comp->renderOffscreen2d(*commandBuffer);

  // Pass 2: composite the canvases into the viewport render target.
  PhGpuColorTargetInfo colorTarget;
  if (_impl->msaaTarget) {
    colorTarget.texture = _impl->msaaTarget.get();
    colorTarget.resolveTexture = _impl->renderTarget.get();
  } else {
    colorTarget.texture = _impl->renderTarget.get();
  }
  colorTarget.clearColor = _impl->clearColor;
  colorTarget.clear = true;
  colorTarget.store = true;

  if (!commandBuffer->beginRenderPass(&colorTarget, 1, nullptr))
    return false;

  commandBuffer->setViewport({0.0f, 0.0f, static_cast<float>(_impl->width),
                              static_cast<float>(_impl->height)});
  commandBuffer->setScissor({0, 0, _impl->width, _impl->height});

  // Viewport ortho: maps scene world coords → NDC with current zoom/pan
  const PhMatrix4f ortho = _impl->view ? *_impl->view : scene.computeOrtho();

  for (auto *canvasLayer : canvases) {
    auto *canvas = canvasLayer->getComponent<PhCanvasLayerComponent>();
    if (!canvas)
      continue;
    // Unit quad → the canvas rect (size/pivot) placed by the node's transform.
    // The master texture already includes the canvas background (cleared to
    // it), so a single textured draw suffices.
    const PhMatrix4f mvp = ortho * canvasLayer->renderMatrix();
    auto *tex = canvas->gpuTexture();
    auto *sampler = canvas->gpuSampler();
    if (tex && tex->isValid() && sampler && sampler->isValid())
      _impl->compositor.drawCanvas(*commandBuffer, mvp, *tex, *sampler,
                                   canvasLayer->opacity());
  }

  // In the viewport's frame rather than a canvas's: the same placement, as
  // a canvas's content is its world matrix under the canvas's.
  for (auto *node : editorOnly)
    for (auto *comp : node->allComponents())
      if (comp->isEnabled())
        comp->render2d(*commandBuffer, ortho, PhGpuTextureFormat::RGBA8);

  if (_impl->editorOverlays) {
    // Hover and selection outlines (under the selection gizmo)
    auto &batch = _impl->outlineBatch;
    batch.setDepthFormat(PhGpuTextureFormat::Unknown);
    batch.clear();
    if (PhLayer *hover = scene.hoverLayer();
        hover && hover->isActiveInHierarchy())
      addLayerOutline(batch, *hover, kHoverColor);
    for (const PhLayer *node : selected)
      if (node && node->isShown())
        addLayerOutline(batch, *node, kSelectionColor);
    batch.flush(*commandBuffer, ortho,
                static_cast<float>(_impl->width) / _impl->pixelRatio,
                static_cast<float>(_impl->height) / _impl->pixelRatio);

    // Gizmo overlays — same viewport ortho, no canvas scissor
    scene.renderOverlays(*commandBuffer, ortho);
  }

  commandBuffer->endRenderPass();

  if (_impl->sharedTarget)
    return _impl->sharedTarget->copyFrom(*commandBuffer, *_impl->renderTarget);

  if (!_impl->renderTarget->download(*commandBuffer, _impl->cpuImage.data(),
                                     _impl->pipelinedReadback))
    return false;

  return true;
}

void PhSceneCompositeRenderer::setView(std::optional<PhMatrix4f> worldToNdc) {
  _impl->view = std::move(worldToNdc);
}

void PhSceneCompositeRenderer::setEditorOverlays(bool on) {
  _impl->editorOverlays = on;
}

const PhImage *PhSceneCompositeRenderer::image() const {
  return _impl->cpuImage.isValid() ? &_impl->cpuImage : nullptr;
}
