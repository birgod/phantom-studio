#pragma once

#include "PhApi.hpp"
#include "PhGpuHandle.hpp"
#include "PhObject.hpp"
#include <memory>

class PhGpuGraphics;

class PH_API PhGpuView : public PhObject {
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  enum class ClearFlags : uint16_t {
    None = 0,
    Color = 0x0001,
    Depth = 0x0002,
    Stencil = 0x0004,
    DiscardColor0 = 0x0008,
    DiscardColor1 = 0x0010,
    DiscardColor2 = 0x0020,
    DiscardColor3 = 0x0040,
    DiscardColor4 = 0x0080,
    DiscardColor5 = 0x0100,
    DiscardColor6 = 0x0200,
    DiscardColor7 = 0x0400,
    DiscardDepth = 0x0800,
    DiscardStencil = 0x1000
  };

  PhGpuView();
  explicit PhGpuView(uint16_t viewId);
  ~PhGpuView() override;

  PhGpuView(const PhGpuView &) = delete;
  PhGpuView &operator=(const PhGpuView &) = delete;
  PhGpuView(PhGpuView &&) noexcept;
  PhGpuView &operator=(PhGpuView &&) noexcept;

  void setViewId(uint16_t viewId);
  uint16_t getViewId() const;

  void setRect(int x, int y, int width, int height);
  void getRect(int &x, int &y, int &width, int &height) const;

  void setClear(ClearFlags flags, uint32_t rgba = 0x000000ff,
                float depth = 1.0f, uint8_t stencil = 0);
  void getClear(ClearFlags &flags, uint32_t &rgba, float &depth,
                uint8_t &stencil) const;

  void setFrameBuffer(PhGpuHandle frameBuffer);
  PhGpuHandle getFrameBuffer() const;

  void setTransform(const float *view, const float *proj);
  void getTransform(float *view, float *proj) const;

  void setScissor(int x, int y, int width, int height);
  void clearScissor();
  bool getScissor(int &x, int &y, int &width, int &height) const;

  void setMode(bool sequential);
  bool isSequential() const;

  void touch();
  void submit();

private:
  void applyState();
};

inline PhGpuView::ClearFlags operator|(PhGpuView::ClearFlags lhs,
                                       PhGpuView::ClearFlags rhs) {
  return static_cast<PhGpuView::ClearFlags>(static_cast<uint16_t>(lhs) |
                                            static_cast<uint16_t>(rhs));
}

inline PhGpuView::ClearFlags operator&(PhGpuView::ClearFlags lhs,
                                       PhGpuView::ClearFlags rhs) {
  return static_cast<PhGpuView::ClearFlags>(static_cast<uint16_t>(lhs) &
                                            static_cast<uint16_t>(rhs));
}

inline bool operator!(PhGpuView::ClearFlags flags) {
  return static_cast<uint16_t>(flags) == 0;
}
