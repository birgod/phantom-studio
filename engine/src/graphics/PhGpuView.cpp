#include "PhGpuView.hpp"
#include "PhEngine.hpp"
#include "PhGpuGraphics.hpp"
#include "PhGraphicsServer.hpp"
#include "PhReflection.hpp"
#include <cstring>

struct PhGpuView::Impl {
  PhGpuGraphics *graphics = nullptr;
  uint16_t viewId = 0;

  int rectX = 0;
  int rectY = 0;
  int rectWidth = 0;
  int rectHeight = 0;

  ClearFlags clearFlags = ClearFlags::None;
  uint32_t clearRgba = 0x000000ff;
  float clearDepth = 1.0f;
  uint8_t clearStencil = 0;

  PhGpuHandle frameBuffer;

  float viewMatrix[16];
  float projMatrix[16];
  bool hasTransform = false;

  int scissorX = 0;
  int scissorY = 0;
  int scissorWidth = 0;
  int scissorHeight = 0;
  bool hasScissor = false;

  bool sequential = false;

  PhGpuGraphics *getGraphics() {
    if (!graphics) {
      auto *graphicsServer =
          PhEngine::getInstance().getServer<PhGraphicsServer>();
      if (graphicsServer) {
        graphics = graphicsServer->getGraphics();
      }
    }
    return graphics;
  }

  Impl() {
    std::memset(viewMatrix, 0, sizeof(viewMatrix));
    std::memset(projMatrix, 0, sizeof(projMatrix));
    for (int i = 0; i < 4; ++i) {
      viewMatrix[i * 4 + i] = 1.0f;
      projMatrix[i * 4 + i] = 1.0f;
    }
  }
};

PhGpuView::PhGpuView() : PhObject(), _impl(std::make_unique<Impl>()) {}

PhGpuView::PhGpuView(uint16_t viewId)
    : PhObject(), _impl(std::make_unique<Impl>()) {
  _impl->viewId = viewId;
}

PhGpuView::~PhGpuView() = default;

PhGpuView::PhGpuView(PhGpuView &&) noexcept = default;
PhGpuView &PhGpuView::operator=(PhGpuView &&) noexcept = default;

void PhGpuView::setViewId(uint16_t viewId) { _impl->viewId = viewId; }

uint16_t PhGpuView::getViewId() const { return _impl->viewId; }

void PhGpuView::setRect(int x, int y, int width, int height) {
  _impl->rectX = x;
  _impl->rectY = y;
  _impl->rectWidth = width;
  _impl->rectHeight = height;
}

void PhGpuView::getRect(int &x, int &y, int &width, int &height) const {
  x = _impl->rectX;
  y = _impl->rectY;
  width = _impl->rectWidth;
  height = _impl->rectHeight;
}

void PhGpuView::setClear(ClearFlags flags, uint32_t rgba, float depth,
                         uint8_t stencil) {
  _impl->clearFlags = flags;
  _impl->clearRgba = rgba;
  _impl->clearDepth = depth;
  _impl->clearStencil = stencil;
}

void PhGpuView::getClear(ClearFlags &flags, uint32_t &rgba, float &depth,
                         uint8_t &stencil) const {
  flags = _impl->clearFlags;
  rgba = _impl->clearRgba;
  depth = _impl->clearDepth;
  stencil = _impl->clearStencil;
}

void PhGpuView::setFrameBuffer(PhGpuHandle frameBuffer) {
  _impl->frameBuffer = frameBuffer;
}

PhGpuHandle PhGpuView::getFrameBuffer() const { return _impl->frameBuffer; }

void PhGpuView::setTransform(const float *view, const float *proj) {
  if (view) {
    std::memcpy(_impl->viewMatrix, view, sizeof(_impl->viewMatrix));
  }
  if (proj) {
    std::memcpy(_impl->projMatrix, proj, sizeof(_impl->projMatrix));
  }
  _impl->hasTransform = (view != nullptr || proj != nullptr);
}

void PhGpuView::getTransform(float *view, float *proj) const {
  if (view) {
    std::memcpy(view, _impl->viewMatrix, sizeof(_impl->viewMatrix));
  }
  if (proj) {
    std::memcpy(proj, _impl->projMatrix, sizeof(_impl->projMatrix));
  }
}

void PhGpuView::setScissor(int x, int y, int width, int height) {
  _impl->scissorX = x;
  _impl->scissorY = y;
  _impl->scissorWidth = width;
  _impl->scissorHeight = height;
  _impl->hasScissor = true;
}

void PhGpuView::clearScissor() { _impl->hasScissor = false; }

bool PhGpuView::getScissor(int &x, int &y, int &width, int &height) const {
  if (_impl->hasScissor) {
    x = _impl->scissorX;
    y = _impl->scissorY;
    width = _impl->scissorWidth;
    height = _impl->scissorHeight;
    return true;
  }
  return false;
}

void PhGpuView::setMode(bool sequential) { _impl->sequential = sequential; }

bool PhGpuView::isSequential() const { return _impl->sequential; }

void PhGpuView::applyState() {
  auto *graphics = _impl->getGraphics();
  if (!graphics) {
    return;
  }

  graphics->setViewRect(_impl->viewId, _impl->rectX, _impl->rectY,
                        _impl->rectWidth, _impl->rectHeight);

  graphics->setViewClear(
      _impl->viewId, static_cast<uint16_t>(_impl->clearFlags), _impl->clearRgba,
      _impl->clearDepth, _impl->clearStencil);

  if (_impl->frameBuffer.isValid()) {
    graphics->setViewFrameBuffer(_impl->viewId, _impl->frameBuffer);
  }

  if (_impl->hasTransform) {
    graphics->setViewTransform(_impl->viewId, _impl->viewMatrix,
                               _impl->projMatrix);
  }

  if (_impl->hasScissor) {
    graphics->setViewScissor(_impl->viewId, _impl->scissorX, _impl->scissorY,
                             _impl->scissorWidth, _impl->scissorHeight);
  }

  graphics->setViewMode(_impl->viewId, _impl->sequential);
}

void PhGpuView::touch() {
  applyState();
  auto *graphics = _impl->getGraphics();
  if (graphics) {
    graphics->touchView(_impl->viewId);
  }
}

void PhGpuView::submit() { applyState(); }

PH_REGISTRATION {
  PhType<PhGpuView>("PhGpuView")
      .constructor<>()
      .constructor<uint16_t>()
      .base_class<PhObject>()
      .begin_enum<PhGpuView::ClearFlags>("ClearFlags")
      .value("None", PhGpuView::ClearFlags::None)
      .value("Color", PhGpuView::ClearFlags::Color)
      .value("Depth", PhGpuView::ClearFlags::Depth)
      .value("Stencil", PhGpuView::ClearFlags::Stencil)
      .value("DiscardColor0", PhGpuView::ClearFlags::DiscardColor0)
      .value("DiscardColor1", PhGpuView::ClearFlags::DiscardColor1)
      .value("DiscardColor2", PhGpuView::ClearFlags::DiscardColor2)
      .value("DiscardColor3", PhGpuView::ClearFlags::DiscardColor3)
      .value("DiscardColor4", PhGpuView::ClearFlags::DiscardColor4)
      .value("DiscardColor5", PhGpuView::ClearFlags::DiscardColor5)
      .value("DiscardColor6", PhGpuView::ClearFlags::DiscardColor6)
      .value("DiscardColor7", PhGpuView::ClearFlags::DiscardColor7)
      .value("DiscardDepth", PhGpuView::ClearFlags::DiscardDepth)
      .value("DiscardStencil", PhGpuView::ClearFlags::DiscardStencil)
      .end_enum()
      .method("setViewId", &PhGpuView::setViewId)
      .method("getViewId", &PhGpuView::getViewId)
      .method("setRect", &PhGpuView::setRect)
      .method("setClear", static_cast<void (PhGpuView::*)(
                              PhGpuView::ClearFlags, uint32_t, float, uint8_t)>(
                              &PhGpuView::setClear))
      .method("setFrameBuffer", &PhGpuView::setFrameBuffer)
      .method("getFrameBuffer", &PhGpuView::getFrameBuffer)
      .method("setScissor", &PhGpuView::setScissor)
      .method("clearScissor", &PhGpuView::clearScissor)
      .method("setMode", &PhGpuView::setMode)
      .method("isSequential", &PhGpuView::isSequential)
      .method("touch", &PhGpuView::touch)
      .method("submit", &PhGpuView::submit);
}
