#pragma once

#include "PhApi.hpp"
#include "PhObject.hpp"
#include <memory>
#include <string>

class PH_API PhGpuWindow : public PhObject {
public:
  PhGpuWindow();
  explicit PhGpuWindow(int width, int height,
                       const std::string &title = "PhantomStudio",
                       bool hidden = false);
  ~PhGpuWindow() override;

  PhGpuWindow(const PhGpuWindow &) = delete;
  PhGpuWindow &operator=(const PhGpuWindow &) = delete;
  PhGpuWindow(PhGpuWindow &&) noexcept;
  PhGpuWindow &operator=(PhGpuWindow &&) noexcept;

  void create(int width, int height, const std::string &title = "PhantomStudio",
              bool hidden = false);
  void destroy();

  bool isValid() const;

  void setTitle(const std::string &title);
  void resize(int width, int height);
  void show();
  void hide();

  int width() const;
  int height() const;
  const std::string &title() const;
  bool isVisible() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
