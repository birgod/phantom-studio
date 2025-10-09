#pragma once

#include "PhApi.hpp"
#include "PhGpuCommand.hpp"
#include "PhGpuContext.hpp"
#include "PhGpuHandle.hpp"
#include "PhGpuTexture.hpp"
#include "PhObject.hpp"
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <vector>

class PH_API PhGpuGraphics : public PhObject {
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGpuGraphics();
  ~PhGpuGraphics() override;

  PhGpuGraphics(const PhGpuGraphics &) = delete;
  PhGpuGraphics &operator=(const PhGpuGraphics &) = delete;
  PhGpuGraphics(PhGpuGraphics &&) = delete;
  PhGpuGraphics &operator=(PhGpuGraphics &&) = delete;

  std::future<bool> initialize();
  std::future<void> shutdown();

  void submitFrame();
  void submitCustomCommand(std::function<void()> func);

  void flush();
  std::future<void> flushAsync();

  bool isInitialized() const;

  PhGpuContext *getContext();
  const PhGpuContext *getContext() const;

  PhGpuHandle getMainWindowHandle() const;
  PhGpuHandle getMainContextHandle() const;

  PhGpuHandle createWindow(int width, int height, const std::string &title,
                           bool hidden = false);
  void destroyWindow(PhGpuHandle handle);

  void setWindowTitle(PhGpuHandle handle, const std::string &title);
  void setWindowSize(PhGpuHandle handle, int width, int height);
  void showWindow(PhGpuHandle handle);
  void hideWindow(PhGpuHandle handle);

  int getWindowWidth(PhGpuHandle handle) const;
  int getWindowHeight(PhGpuHandle handle) const;
  std::string getWindowTitle(PhGpuHandle handle) const;
  bool isWindowVisible(PhGpuHandle handle) const;
  PhGpuHandle getWindowContextHandle(PhGpuHandle windowHandle) const;

  void *getContextNativeHandle(PhGpuHandle handle) const;
  PhGpuHandle getContextWindowHandle(PhGpuHandle contextHandle) const;

  PhGpuHandle
  createTexture2d(int width, int height, PhGpuTexture::Format format,
                  const void *data = nullptr, size_t dataSize = 0,
                  PhGpuTexture::Usage usage = PhGpuTexture::Usage::Sampled);

  PhGpuHandle
  createFrameBuffer(PhGpuHandle colorTexture,
                    PhGpuHandle depthTexture = PhGpuHandle::Invalid());
  void destroyFrameBuffer(PhGpuHandle handle);

  void destroyTexture(PhGpuHandle handle);

  PhGpuResourceState getResourceState(PhGpuHandle handle) const;
  bool isResourceReady(PhGpuHandle handle) const;

  std::shared_future<void> waitForResource(PhGpuHandle handle);

  void setViewRect(uint16_t viewId, int x, int y, int width, int height);
  void setViewClear(uint16_t viewId, uint16_t flags, uint32_t rgba, float depth,
                    uint8_t stencil);
  void setViewFrameBuffer(uint16_t viewId, PhGpuHandle frameBuffer);
  void setViewTransform(uint16_t viewId, const float *view, const float *proj);
  void setViewScissor(uint16_t viewId, int x, int y, int width, int height);
  void setViewMode(uint16_t viewId, bool sequential);
  void touchView(uint16_t viewId);

private:
  void gpuThreadLoop();
  void enqueueCommand(PhGpuCommand &&command);

  std::vector<PhGpuCommand> _pendingCommands;
};
