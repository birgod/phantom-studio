#pragma once

#include "core/PhObject.hpp"
#include "reflection/PhApi.hpp"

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
  // As above, and when `utility`, a window the desktop does not list: no
  // taskbar button and no entry in the window switcher. It can only be chosen
  // at creation. Where there is a title bar, Windows draws a tool window's --
  // thinner, with a close button alone.
  void create(int width, int height, const std::string &title, bool hidden,
              bool utility);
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
  // The display the window is on (an id PhDisplay::list() gives); 0 when
  // invalid.
  uint32_t displayId() const;

  // Keep the window above every window that is not itself always-on-top, even
  // while another window has focus.
  void setAlwaysOnTop(bool enabled);

  // Put the window on `displayId` (0 = leave it where it is) and, when
  // `fullscreen`, make it fullscreen *there*.
  //
  // The two cannot be separate steps. A window goes fullscreen on the display
  // it currently occupies, and a position request is asynchronous, so "move,
  // then fullscreen" races: at startup the move has not landed yet and the
  // window fills whatever screen the compositor first placed it on -- the
  // primary one. Naming the target display's mode says which screen to use
  // outright, which also works where a client cannot position itself at all
  // (Wayland).
  //
  // A hidden window is placed at once and goes fullscreen when it is shown.
  bool placeOnDisplay(uint32_t displayId, bool fullscreen);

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
