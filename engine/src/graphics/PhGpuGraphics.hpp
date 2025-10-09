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

  std::future<bool> initialize(int width, int height);
  std::future<void> shutdown();

  void submitFrame();
  void submitCustomCommand(std::function<void()> func);

  void flush();
  std::future<void> flushAsync();

  bool isInitialized() const;

  PhGpuContext *getContext();
  const PhGpuContext *getContext() const;

  PhGpuHandle getMainWindowHandle() const;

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

  PhGpuHandle createContext(int width, int height, bool offscreen = false);
  void destroyContext(PhGpuHandle handle);

  int getContextWidth(PhGpuHandle handle) const;
  int getContextHeight(PhGpuHandle handle) const;
  void *getContextNativeHandle(PhGpuHandle handle) const;

  PhGpuHandle createTexture2d(int width, int height,
                              PhGpuTexture::Format format,
                              const void *data = nullptr, size_t dataSize = 0);

  PhGpuHandle
  createRenderTexture(int width, int height,
                      PhGpuTexture::Format format = PhGpuTexture::Format::RGBA8,
                      bool useDepth = true);

  void destroyTexture(PhGpuHandle handle);

  PhGpuResourceState getResourceState(PhGpuHandle handle) const;
  bool isResourceReady(PhGpuHandle handle) const;

  std::shared_future<void> waitForResource(PhGpuHandle handle);

private:
  void gpuThreadLoop();
  void enqueueCommand(PhGpuCommand &&command);

  std::vector<PhGpuCommand> _pendingCommands;
};
