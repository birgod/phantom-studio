#pragma once

#include "PhApi.hpp"
#include "PhGpuContext.hpp"
#include "PhGpuHandle.hpp"
#include "PhObject.hpp"
#include <memory>
#include <string>

class PhGpuGraphics;

class PH_API PhGpuWindow : public PhObject {
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGpuWindow();
  explicit PhGpuWindow(int width, int height,
                       const std::string &title = "PhantomStudio",
                       bool hidden = false, PhGpuContext *context = nullptr);
  ~PhGpuWindow() override;

  PhGpuWindow(const PhGpuWindow &) = delete;
  PhGpuWindow &operator=(const PhGpuWindow &) = delete;
  PhGpuWindow(PhGpuWindow &&) noexcept;
  PhGpuWindow &operator=(PhGpuWindow &&) noexcept;

  void create(int width, int height, const std::string &title = "PhantomStudio",
              bool hidden = false, PhGpuContext *context = nullptr);
  void destroy();

  bool isValid() const;
  bool isReady() const;
  void waitUntilReady();

  void setTitle(const std::string &title);
  void resize(int width, int height);
  void show();
  void hide();

  void setContext(PhGpuContext *context);
  PhGpuContext *getContext();
  const PhGpuContext *getContext() const;

  int width() const;
  int height() const;
  const std::string &title() const;
  bool isVisible() const;

  PhGpuHandle getHandle() const;

  static PhGpuWindow *getMain();
};
