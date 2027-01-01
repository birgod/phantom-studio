#include "scene/composite/components/PhCropEditLayerComponent.hpp"

#include "PhEngine.hpp"
#include "command/PhCommandServer.hpp"
#include "command/property/PhSetPropertyCommand.hpp"
#include "core/PhByteArray.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "math/PhMatrix.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "render/PhShapeRenderer2d.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhCroppableLayer.hpp"
#include "scene/composite/components/PhTextureProvider2d.hpp"
#include "serialization/PhReflectionArchive.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>

static constexpr float kDragDeadZonePx = 3.0f;
static constexpr float kArmPx = 14.0f; // a corner handle's arms
static constexpr float kBarPx = 18.0f; // an edge handle's bar
static constexpr float kHandleWidthPx = 4.0f;
static constexpr float kHaloWidthPx =
    7.0f; // drawn under, so it reads on any picture
static constexpr float kGhostAlpha = 0.4f; // the picture outside the window

static const PhColor kHandleColor{0.08f, 0.08f, 0.08f, 1.0f};
static const PhColor kHandleHotColor{0.2f, 0.6f, 1.0f, 1.0f};
static const PhColor kHaloColor{1.0f, 1.0f, 1.0f, 0.95f};
static const PhColor kWindowColor{1.0f, 1.0f, 1.0f, 0.9f};
static const PhColor kPictureColor{1.0f, 1.0f, 1.0f, 0.45f};

namespace {

// Handle order of controlPoints(): clockwise from the top-left.
enum Handle { TL, T, TR, R, BR, B, BL, L, kHandleCount };

bool movesLeft(int h) { return h == TL || h == BL || h == L; }
bool movesRight(int h) { return h == TR || h == BR || h == R; }
bool movesTop(int h) { return h == TL || h == TR || h == T; }
bool movesBottom(int h) { return h == BL || h == BR || h == B; }

PhVector2f transformPoint2d(const PhMatrix4f &m, const PhVector2f &p) {
  return {m(0, 0) * p.x() + m(0, 1) * p.y() + m(0, 3),
          m(1, 0) * p.x() + m(1, 1) * p.y() + m(1, 3)};
}

float clampSafe(float v, float lo, float hi) {
  return std::min(std::max(v, lo), hi);
}

// How the node's [0,1] local frame (y up) lies on the picture's UVs (v down),
// given the crop and the flips -- the same mapping the renderer draws with.
struct CropFrame {
  PhRectf source{0.0f, 0.0f, 1.0f, 1.0f};
  bool flipH = false;
  bool flipV = false;
  // Where the picture is in the texture (PhCroppableLayer::uncropped).
  PhRectf within{0.0f, 0.0f, 1.0f, 1.0f};

  float u(float x) const {
    return source.x() + source.width() * (flipH ? 1.0f - x : x);
  }
  float v(float y) const {
    return source.y() + source.height() * (flipV ? y : 1.0f - y);
  }
  float x(float u) const {
    const float t = (u - source.x()) / source.width();
    return flipH ? 1.0f - t : t;
  }
  float y(float v) const {
    const float t = (v - source.y()) / source.height();
    return flipV ? t : 1.0f - t;
  }

  // The whole picture, in the local frame: the window is [0,1] inside it.
  PhRectf picture() const {
    return PhRectf::fromMinMax({x(0.0f), y(0.0f)}, {x(1.0f), y(1.0f)});
  }

  // The crop that leaves the local rect `window` showing.
  PhTextureCrop2d cropFor(const PhRectf &window) const {
    return PhTextureCrop2d::fromSourceRect(
        PhRectf::fromMinMax({u(window.min().x()), v(window.min().y())},
                            {u(window.max().x()), v(window.max().y())}));
  }
};

PhVector2f normalizedOr(const PhVector2f &v, const PhVector2f &fallback) {
  const float len = v.norm();
  return len > 1e-4f ? PhVector2f(v / len) : fallback;
}

// Uniform layouts of sprite.vert / sprite.frag.
struct GhostVertUniform {
  float mvp[16];
};
struct GhostFragUniform {
  float tint[4];
  int flags[4]; // flags[0]: sample the texture
};

} // namespace

struct PhCropEditLayerComponent::Impl {
  PhPrimitiveBatch lineBatch;

  int hotHandle = -1;
  bool hotPicture = false;

  enum class Drag { None, Edges, Pan };
  Drag drag = Drag::None;
  int dragHandle = -1;
  bool dragMoved = false;
  PhVector2f pressViewport;
  PhVector2f startMouseLocal;
  PhMatrix4f startRender = PhMatrix4f::Identity();
  PhMatrix4f startRenderInv = PhMatrix4f::Identity();
  PhMatrix4f parentInv = PhMatrix4f::Identity();
  PhVector2f startSize;
  PhVector2f startPosition;
  PhVector2f pivot;
  PhTextureCrop2d startCrop;
  CropFrame startFrame;

  // The faint picture around the window: its own small sprite pipeline, since
  // what it draws is a part of a texture the renderer does not draw.
  std::unique_ptr<PhGpuShader> ghostShader;
  std::shared_ptr<PhGpuPipeline> ghostPipeline;
  std::unique_ptr<PhGpuBuffer> ghostVertices;
  std::unique_ptr<PhGpuBuffer> ghostIndices;
  bool ghostUploaded = false;
  CropFrame ghostFrame; // what the buffers hold
  uint32_t ghostIndexCount = 0;

  bool ensureGhostPipeline();
  bool uploadGhost(const CropFrame &frame);
  void releaseGpu() {
    lineBatch.invalidate();
    ghostPipeline.reset();
    ghostShader.reset();
    ghostVertices.reset();
    ghostIndices.reset();
    ghostUploaded = false;
  }
};

bool PhCropEditLayerComponent::Impl::ensureGhostPipeline() {
  if (ghostPipeline)
    return true;
  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return false;
  auto *device = gs->device();

  auto shader = device->newShader();
  if (!shader->loadVertexBytecodeFromFile("exe://shader/sprite.vert.spv") ||
      !shader->loadFragmentBytecodeFromFile("exe://shader/sprite.frag.spv"))
    return false;
  shader->setVertexUniformBufferCount(1);
  shader->setFragmentSamplerCount(1);
  // The sprite block and the colour block (PhColorBlock2d).
  shader->setFragmentUniformBufferCount(2);
  if (!shader->create() || !shader->isValid())
    return false;

  PhGpuGraphicsPipelineDesc desc;
  desc.shader = shader.get();
  desc.topology = PhGpuPrimitiveTopology::TriangleList;
  PhGpuVertexAttribute pos;
  pos.location = 0;
  pos.binding = 0;
  pos.format = PhGpuVertexFormat::Float2;
  pos.offset = 0;
  desc.vertexAttributes.push_back(pos);
  PhGpuVertexAttribute uv;
  uv.location = 1;
  uv.binding = 0;
  uv.format = PhGpuVertexFormat::Float2;
  uv.offset = sizeof(float) * 2;
  desc.vertexAttributes.push_back(uv);
  PhGpuVertexBinding vb;
  vb.binding = 0;
  vb.stride = sizeof(float) * 4;
  vb.inputRate = PhGpuVertexInputRate::Vertex;
  desc.vertexBindings.push_back(vb);

  // The editor's viewport pass, which the canvases composite into.
  desc.colorAttachmentFormats.push_back(PhGpuTextureFormat::RGBA8);
  desc.sampleCount = gs->msaaSampleCount();
  desc.depthTestEnable = false;
  desc.depthWriteEnable = false;
  desc.depthAttachmentFormat = PhGpuTextureFormat::Unknown;
  desc.blendEnable = true;
  desc.srcColorBlendFactor = PhGpuBlendFactor::SrcAlpha;
  desc.dstColorBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
  desc.colorBlendOp = PhGpuBlendOp::Add;
  desc.srcAlphaBlendFactor = PhGpuBlendFactor::One;
  desc.dstAlphaBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
  desc.alphaBlendOp = PhGpuBlendOp::Add;

  auto pipeline = device->newPipeline();
  pipeline->setDescriptor(desc);
  if (!pipeline->create())
    return false;
  ghostShader = std::move(shader);
  ghostPipeline = std::move(pipeline);
  return true;
}

bool PhCropEditLayerComponent::Impl::uploadGhost(const CropFrame &frame) {
  if (ghostUploaded && ghostFrame.source == frame.source &&
      ghostFrame.within == frame.within && ghostFrame.flipH == frame.flipH &&
      ghostFrame.flipV == frame.flipV)
    return ghostIndexCount > 0;

  // Up to four strips: the picture beside, above and below the window. Not
  // the window itself -- the layer is drawn there already, with its tint,
  // material and warp, and a copy over it would hide them.
  const PhRectf pic = frame.picture();
  std::vector<PhRectf> strips;
  if (pic.min().x() < 0.0f)
    strips.push_back(PhRectf::fromMinMax(pic.min(), {0.0f, pic.max().y()}));
  if (pic.max().x() > 1.0f)
    strips.push_back(PhRectf::fromMinMax({1.0f, pic.min().y()}, pic.max()));
  if (pic.min().y() < 0.0f)
    strips.push_back(PhRectf::fromMinMax({0.0f, pic.min().y()}, {1.0f, 0.0f}));
  if (pic.max().y() > 1.0f)
    strips.push_back(PhRectf::fromMinMax({0.0f, 1.0f}, {1.0f, pic.max().y()}));

  ghostFrame = frame;
  ghostUploaded = true;
  ghostIndexCount = static_cast<uint32_t>(strips.size() * 6);
  if (strips.empty())
    return false;

  std::vector<float> verts;
  std::vector<uint16_t> indices;
  for (const PhRectf &s : strips) {
    const uint16_t base = static_cast<uint16_t>(verts.size() / 4);
    for (const PhVector2f &p :
         {s.min(), PhVector2f(s.max().x(), s.min().y()), s.max(),
          PhVector2f(s.min().x(), s.max().y())}) {
      const PhRectf &within = frame.within;
      verts.insert(verts.end(),
                   {p.x(), p.y(), within.x() + frame.u(p.x()) * within.width(),
                    within.y() + frame.v(p.y()) * within.height()});
    }
    indices.insert(indices.end(), {base, static_cast<uint16_t>(base + 1),
                                   static_cast<uint16_t>(base + 2), base,
                                   static_cast<uint16_t>(base + 2),
                                   static_cast<uint16_t>(base + 3)});
  }

  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return false;
  auto *device = gs->device();
  // Sized for the most strips there can be, so a drag re-uploads into the
  // same buffers rather than making new ones per move.
  constexpr uint32_t kVertexBytes = 4 * 4 * 4 * sizeof(float);
  constexpr uint32_t kIndexBytes = 4 * 6 * sizeof(uint16_t);
  if (!ghostVertices) {
    ghostVertices = device->newBuffer();
    ghostVertices->setType(PhGpuBufferType::Vertex);
    ghostVertices->setUsage(PhGpuBufferUsage::Static);
    ghostVertices->setSize(kVertexBytes);
    if (!ghostVertices->create()) {
      ghostVertices.reset();
      return false;
    }
  }
  if (!ghostIndices) {
    ghostIndices = device->newBuffer();
    ghostIndices->setType(PhGpuBufferType::Index);
    ghostIndices->setUsage(PhGpuBufferUsage::Static);
    ghostIndices->setSize(kIndexBytes);
    if (!ghostIndices->create()) {
      ghostIndices.reset();
      return false;
    }
  }
  ghostVertices->update(
      PhByteArray(reinterpret_cast<const uint8_t *>(verts.data()),
                  static_cast<uint32_t>(verts.size() * sizeof(float))));
  ghostIndices->update(
      PhByteArray(reinterpret_cast<const uint8_t *>(indices.data()),
                  static_cast<uint32_t>(indices.size() * sizeof(uint16_t))));
  return true;
}

PhCropEditLayerComponent::PhCropEditLayerComponent()
    : _impl(std::make_unique<Impl>()) {
  setFlag(PhComponentFlag::EditorOnly);
}
PhCropEditLayerComponent::~PhCropEditLayerComponent() = default;

PhLayerComponent *PhCropEditLayerComponent::targetComponent() const {
  auto *node = layer();
  if (!node)
    return nullptr;
  // The source the renderer draws: the node's enabled texture provider, when
  // that one can be cropped.
  for (auto *component : node->allComponents())
    if (component->isEnabled() &&
        dynamic_cast<PhTextureProvider2d *>(component))
      return dynamic_cast<PhCroppableLayer *>(component) ? component : nullptr;
  return nullptr;
}

PhCroppableLayer *PhCropEditLayerComponent::croppable() const {
  return dynamic_cast<PhCroppableLayer *>(targetComponent());
}

PhTextureProvider2d *PhCropEditLayerComponent::textureProvider() const {
  return dynamic_cast<PhTextureProvider2d *>(targetComponent());
}

bool PhCropEditLayerComponent::hasTarget() const {
  return targetComponent() != nullptr;
}

bool PhCropEditLayerComponent::isDragging() const {
  return _impl->drag != Impl::Drag::None;
}

std::vector<PhVector2f> PhCropEditLayerComponent::controlPoints() const {
  return {{0.0f, 1.0f}, {0.5f, 1.0f}, {1.0f, 1.0f}, {1.0f, 0.5f},
          {1.0f, 0.0f}, {0.5f, 0.0f}, {0.0f, 0.0f}, {0.0f, 0.5f}};
}

size_t PhCropEditLayerComponent::highlighted() const {
  return static_cast<size_t>(_impl->hotHandle + 1);
}

PhCursorShape PhCropEditLayerComponent::desiredCursor() const {
  const int handle =
      _impl->drag == Impl::Drag::Edges ? _impl->dragHandle : _impl->hotHandle;
  if (handle < 0)
    return (_impl->drag == Impl::Drag::Pan || _impl->hotPicture)
               ? PhCursorShape::Move
               : PhCursorShape::Default;
  // Which way the handle points on screen, so a turned layer gets the cursor
  // its edge actually moves along.
  const PhVector2f d =
      localToViewport(controlPoints()[handle]) - localToViewport({0.5f, 0.5f});
  float degrees = std::atan2(d.y(), d.x()) * 180.0f / std::numbers::pi_v<float>;
  if (degrees < 0.0f)
    degrees += 180.0f;
  switch (static_cast<int>(std::lround(degrees / 45.0f)) % 4) {
  case 0:
    return PhCursorShape::ResizeH;
  case 1:
    return PhCursorShape::ResizeNWSE; // viewport y runs down
  case 2:
    return PhCursorShape::ResizeV;
  default:
    return PhCursorShape::ResizeNESW;
  }
}

void PhCropEditLayerComponent::onStop() { _impl->releaseGpu(); }

// ---------------------------------------------------------------------------
// Events
// ---------------------------------------------------------------------------
namespace {
CropFrame currentFrame(const PhCroppableLayer &crop,
                       const PhTextureProvider2d &tp) {
  CropFrame frame;
  frame.source = crop.crop().sourceRect();
  frame.within = crop.uncropped();
  frame.flipH = tp.flipHorizontal();
  frame.flipV = tp.flipVertical();
  return frame;
}
} // namespace

bool PhCropEditLayerComponent::onMouseButton(const PhMouseButtonEvent &e) {
  if (e.button != PhMouseButtonEvent::Button::Left)
    return false;
  auto *node = layer();
  auto *crop = croppable();
  auto *tp = textureProvider();
  if (!node || !crop || !tp)
    return false;

  if (e.action == PhMouseButtonEvent::Action::Press) {
    const CropFrame frame = currentFrame(*crop, *tp);
    const int hit = hitTest({e.x, e.y});
    const PhVector2f local = viewportToLocal(e.x, e.y);
    // Off the picture altogether is not this tool's: the editor takes it as
    // leaving the crop.
    if (hit < 0 && !frame.picture().contains(local))
      return false;

    auto &d = *_impl;
    d.drag = hit >= 0 ? Impl::Drag::Edges : Impl::Drag::Pan;
    d.dragHandle = hit;
    d.dragMoved = false;
    d.pressViewport = {e.x, e.y};
    d.startMouseLocal = local;
    d.startRender = node->renderMatrix();
    d.startRenderInv = d.startRender.inverse();
    d.parentInv = node->parent()
                      ? PhMatrix4f(node->parent()->worldMatrix().inverse())
                      : PhMatrix4f::Identity();
    d.startSize = node->size();
    d.startPosition = node->position();
    d.pivot = node->pivot();
    d.startCrop = crop->crop();
    d.startFrame = frame;
    return true;
  }

  if (e.action != PhMouseButtonEvent::Action::Release || !isDragging())
    return false;
  auto &d = *_impl;
  const Impl::Drag drag = d.drag;
  d.drag = Impl::Drag::None;
  d.dragHandle = -1;
  if (!d.dragMoved)
    return true;

  auto *cs = PhEngine::instance().findSubsystem<PhCommandServer>();
  if (!cs)
    return true; // nothing to record it in: the drag simply stands
  auto *target = targetComponent();
  const PhTextureCrop2d finalCrop = crop->crop();
  const PhVector2f finalSize = node->size();
  const PhVector2f finalPosition = node->position();
  // Back to where the drag began, so the commands carry the whole change and
  // undo returns to it.
  crop->setCrop(d.startCrop);
  if (drag == Impl::Drag::Edges && !node->isPlaced()) {
    node->setSize(d.startSize);
    node->setPosition(d.startPosition);
  }

  auto vec2 = [](const PhVector2f &v) {
    return PhVariant(std::make_shared<PhVector2f>(v));
  };
  const PhVariant oldCrop(std::make_shared<PhTextureCrop2d>(d.startCrop));
  const PhVariant newCrop(std::make_shared<PhTextureCrop2d>(finalCrop));
  const bool cropChanged = d.startCrop != finalCrop;
  const bool sizeChanged =
      drag == Impl::Drag::Edges &&
      !PhReflectionArchive::valueEquals(vec2(d.startSize), vec2(finalSize));
  const bool positionChanged = drag == Impl::Drag::Edges &&
                               !PhReflectionArchive::valueEquals(
                                   vec2(d.startPosition), vec2(finalPosition));
  const size_t count =
      (cropChanged ? 1 : 0) + (sizeChanged ? 1 : 0) + (positionChanged ? 1 : 0);
  PhCommandGroupScope group(cs, count, "Crop");
  if (cropChanged)
    cs->execute(std::make_unique<PhSetPropertyCommand>(target, "crop", oldCrop,
                                                       newCrop));
  if (sizeChanged)
    cs->execute(std::make_unique<PhSetPropertyCommand>(
        node, "size", vec2(d.startSize), vec2(finalSize)));
  if (positionChanged)
    cs->execute(std::make_unique<PhSetPropertyCommand>(
        node, "position", vec2(d.startPosition), vec2(finalPosition)));
  return true;
}

bool PhCropEditLayerComponent::onMouseMove(const PhMouseMoveEvent &e) {
  auto *node = layer();
  auto *crop = croppable();
  auto *tp = textureProvider();
  if (!node || !crop || !tp)
    return false;
  auto &d = *_impl;

  if (!isDragging()) {
    d.hotHandle = hitTest({e.x, e.y});
    d.hotPicture =
        d.hotHandle < 0 &&
        currentFrame(*crop, *tp).picture().contains(viewportToLocal(e.x, e.y));
    return false;
  }

  // A press that barely moves is a click, and leaves everything as it was.
  if (!d.dragMoved) {
    const float mdx = e.x - d.pressViewport.x();
    const float mdy = e.y - d.pressViewport.y();
    if (std::sqrt(mdx * mdx + mdy * mdy) <= kDragDeadZonePx)
      return true;
    d.dragMoved = true;
  }

  auto *scene = static_cast<PhSceneComposite *>(node->scene());
  if (!scene)
    return true;
  // In the frame the drag began in: the node moves and resizes under it.
  const PhVector2f mouse =
      transformPoint2d(d.startRenderInv, scene->viewportToWorld(e.x, e.y));
  const PhRectf pic = d.startFrame.picture();

  if (d.drag == Impl::Drag::Pan) {
    // The picture follows the mouse under a window that stays put, as far as
    // the picture still covers the window.
    const PhVector2f delta = mouse - d.startMouseLocal;
    const float dx = clampSafe(delta.x(), 1.0f - pic.max().x(), -pic.min().x());
    const float dy = clampSafe(delta.y(), 1.0f - pic.max().y(), -pic.min().y());
    crop->setCrop(d.startFrame.cropFor(PhRectf(-dx, -dy, 1.0f, 1.0f)));
    return true;
  }

  // An edge goes as far as the picture does, and stops short of the opposite
  // edge by the narrowest crop there is.
  const float minW = pic.width() * PhTextureCrop2d::kMinVisible * 2.0f;
  const float minH = pic.height() * PhTextureCrop2d::kMinVisible * 2.0f;
  float x0 = 0.0f, x1 = 1.0f, y0 = 0.0f, y1 = 1.0f;
  const int h = d.dragHandle;
  if (movesLeft(h))
    x0 = clampSafe(mouse.x(), pic.min().x(), x1 - minW);
  if (movesRight(h))
    x1 = clampSafe(mouse.x(), x0 + minW, pic.max().x());
  if (movesBottom(h))
    y0 = clampSafe(mouse.y(), pic.min().y(), y1 - minH);
  if (movesTop(h))
    y1 = clampSafe(mouse.y(), y0 + minH, pic.max().y());
  const PhRectf window = PhRectf::fromMinMax({x0, y0}, {x1, y1});

  // The node becomes the window, placed where the window is: same turn, same
  // scale, its pivot at the same fraction of it.
  const PhVector2f pivotLocal(x0 + d.pivot.x() * window.width(),
                              y0 + d.pivot.y() * window.height());
  crop->setCrop(d.startFrame.cropFor(window));
  // Where a layout places it, it stays.
  if (node->isPlaced())
    return true;
  node->setSize(
      {d.startSize.x() * window.width(), d.startSize.y() * window.height()});
  node->setPosition(transformPoint2d(
      d.parentInv, transformPoint2d(d.startRender, pivotLocal)));
  return true;
}

// ---------------------------------------------------------------------------
// Render
// ---------------------------------------------------------------------------
void PhCropEditLayerComponent::renderOverlay(PhGpuCommandBuffer &cb,
                                             const PhMatrix4f &ortho) {
  auto *node = layer();
  auto *crop = croppable();
  auto *tp = textureProvider();
  auto *scene = node ? static_cast<PhSceneComposite *>(node->scene()) : nullptr;
  if (!node || !crop || !tp || !scene)
    return;
  const float vpW = static_cast<float>(scene->viewportWidth());
  const float vpH = static_cast<float>(scene->viewportHeight());
  if (vpW <= 0.0f || vpH <= 0.0f)
    return;
  const CropFrame frame = currentFrame(*crop, *tp);

  // The picture outside the window, faint.
  PhTextureResource *texture = tp->providedTexture();
  PhGpuTexture *gpuTexture = texture ? texture->gpuTexture() : nullptr;
  PhGpuSampler *gpuSampler = texture ? texture->gpuSampler() : nullptr;
  if (gpuTexture && gpuTexture->isValid() && gpuSampler &&
      gpuSampler->isValid() && _impl->ensureGhostPipeline() &&
      _impl->uploadGhost(frame)) {
    cb.bindGraphicsPipeline(*_impl->ghostPipeline);
    cb.bindVertexBuffer(0, *_impl->ghostVertices, 0);
    cb.bindIndexBuffer(*_impl->ghostIndices, 0, true);
    GhostVertUniform vu{};
    const PhMatrix4f mvp = ortho * node->renderMatrix();
    std::memcpy(vu.mvp, mvp.data(), sizeof(vu.mvp));
    cb.pushVertexUniformData(
        0, PhByteArray(reinterpret_cast<const uint8_t *>(&vu), sizeof(vu)));
    cb.bindFragmentSampler(0, *gpuTexture, *gpuSampler);
    GhostFragUniform fu{{1.0f, 1.0f, 1.0f, kGhostAlpha}, {1, 0, 0, 0}};
    cb.pushFragmentUniformData(
        0, PhByteArray(reinterpret_cast<const uint8_t *>(&fu), sizeof(fu)));
    // Into the viewport, an SDR picture.
    const PhColorBlock2d colorBlock =
        phColorBlock2d(phHoldsLinearLight(gpuTexture->format()), false);
    cb.pushFragmentUniformData(
        1, PhByteArray(reinterpret_cast<const uint8_t *>(&colorBlock),
                       sizeof(colorBlock)));
    cb.drawIndexed(_impl->ghostIndexCount, 1, 0, 0, 0);
  }

  // Outlines and handles in viewport pixels, so the handles keep their size
  // and shape at any zoom and turn.
  PhMatrix4f pixels = PhMatrix4f::Identity();
  pixels(0, 0) = 2.0f / vpW;
  pixels(0, 3) = -1.0f;
  pixels(1, 1) = -2.0f / vpH;
  pixels(1, 3) = 1.0f;
  auto vp = [&](const PhVector2f &local) {
    const PhVector2f p = localToViewport(local);
    return PhVector3f(p.x(), p.y(), 0.0f);
  };

  auto &lines = _impl->lineBatch;
  lines.setDepthFormat(PhGpuTextureFormat::Unknown);
  lines.clear();
  const PhRectf pic = frame.picture();
  const PhVector3f picture[4] = {
      vp(pic.min()), vp({pic.max().x(), pic.min().y()}), vp(pic.max()),
      vp({pic.min().x(), pic.max().y()})};
  lines.addPolyline(picture, 4, 1.0f, kPictureColor, true);
  const PhVector3f window[4] = {vp({0.0f, 0.0f}), vp({1.0f, 0.0f}),
                                vp({1.0f, 1.0f}), vp({0.0f, 1.0f})};
  lines.addPolyline(window, 4, 1.5f, kWindowColor, true);

  const std::vector<PhVector2f> handles = controlPoints();
  const int active =
      _impl->drag == Impl::Drag::Edges ? _impl->dragHandle : _impl->hotHandle;
  auto drawHandle = [&](int i, float width, const PhColor &color) {
    const PhVector3f at = vp(handles[i]);
    const PhVector2f p(at.x(), at.y());
    // Neighbours along the window's edge: a corner's arms run toward them, an
    // edge's bar lies between them.
    const PhVector3f prev3 = vp(handles[(i + kHandleCount - 1) % kHandleCount]);
    const PhVector3f next3 = vp(handles[(i + 1) % kHandleCount]);
    const PhVector2f prev(prev3.x(), prev3.y());
    const PhVector2f next(next3.x(), next3.y());
    if (i % 2 == 0) {
      for (const PhVector2f &to : {prev, next}) {
        const PhVector2f dir = normalizedOr(to - p, {1.0f, 0.0f});
        const float arm = std::min(kArmPx, (to - p).norm() * 0.9f);
        const PhVector2f end = p + dir * arm;
        lines.addLine(at, {end.x(), end.y(), 0.0f}, width, color,
                      PhGpuLineCap::Butt);
      }
    } else {
      const PhVector2f dir = normalizedOr(next - prev, {1.0f, 0.0f});
      const float half = std::min(kBarPx * 0.5f, (next - prev).norm() * 0.2f);
      const PhVector2f a = p - dir * half, b = p + dir * half;
      lines.addLine({a.x(), a.y(), 0.0f}, {b.x(), b.y(), 0.0f}, width, color,
                    PhGpuLineCap::Butt);
    }
  };
  for (int i = 0; i < kHandleCount; ++i)
    drawHandle(i, kHaloWidthPx, kHaloColor);
  for (int i = 0; i < kHandleCount; ++i)
    drawHandle(i, kHandleWidthPx, i == active ? kHandleHotColor : kHandleColor);

  lines.flush(cb, pixels, vpW, vpH);
}

PH_REGISTRATION {
  PhType<PhCropEditLayerComponent>("CropEditLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::EditorOnly);
}
