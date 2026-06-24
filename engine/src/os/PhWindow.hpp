#pragma once

#include "PhApi.hpp"
#include "PhObject.hpp"
#include <memory>
#include <string>

class PH_API PhWindow : public PhObject {
public:
  PhWindow();
  explicit PhWindow(int width, int height,
                    const std::string &title = "PhantomStudio",
                    bool hidden = false);
  ~PhWindow() override;

  PhWindow(const PhWindow &) = delete;
  PhWindow &operator=(const PhWindow &) = delete;
  PhWindow(PhWindow &&) noexcept;
  PhWindow &operator=(PhWindow &&) noexcept;

  void create(int width, int height, const std::string &title = "PhantomStudio",
              bool hidden = false);
  void destroy();

  bool isValid() const;

  void setTitle(const std::string &title);
  void resize(int width, int height);
  void show();
  void hide();

  // Borderless fullscreen on the window's current display.
  void setFullscreen(bool enabled);
  bool isFullscreen() const;
  // Center the window on the given display (SDL_DisplayID; 0 = primary).
  void moveToDisplay(uint32_t displayId);

  int width() const;
  int height() const;
  const std::string &title() const;
  bool isVisible() const;

  // Native SDL_Window* (for GPU swapchain claim / interop). Null when invalid.
  void *nativeWindow() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
