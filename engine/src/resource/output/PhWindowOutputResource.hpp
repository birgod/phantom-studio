#pragma once

#include "PhOutputResource.hpp"
#include <string>

/**
 * @brief A screen in the venue, as an asset
 *
 * "Projector L" is a role the show refers to, and how it presents -- which
 * screen, fullscreen or not, how large a window -- is part of the show, the
 * same way a mapping file in any other tool carries its own output setup.
 *
 * **The screen is named, not numbered.** An SDL_DisplayID is only valid within
 * the run that read it: a reboot or a replugged cable can hand the number that
 * meant the projector to the desk monitor. The name is resolved to an id each
 * time a window is opened, and a name nothing answers to falls back to the
 * primary display -- which is what taking a project to another venue looks
 * like, and where re-patching starts.
 */
class PH_API PhWindowOutputResource : public PhOutputResource {
public:
  PhWindowOutputResource();
  ~PhWindowOutputResource() override;

  std::unique_ptr<PhOutputTarget>
  createTarget(const PhOutputBinding &binding) override;

  bool occupiesDisplay() const override { return true; }

  // A window runs at its own size (fullscreen, at its screen's).
  PhVector2i defaultResolution() const override { return _windowSize; }

  uint32_t occupiedDisplay() const override;

  // The screen this plays on, by name. The primary display is the standing
  // answer, so choosing it is also how a screen assignment is undone.
  void setScreen(const std::string &screen);
  const std::string &getScreen() const;

  // The screens attached right now, for the property panel's dropdown. A screen
  // this device names but which is not attached is listed too: snapping the
  // shown value to "primary" would hide an unplugged projector behind an answer
  // that looks deliberate.
  std::string getScreenOptions() const;

  void setFullscreen(bool fullscreen);
  bool getFullscreen() const;

  // How large the window is when it is not fullscreen. The canvas is fitted
  // into it, so a 4K canvas can perfectly well be watched in a small window
  // while rigging. 1280x720 rather than the screen's own size by default: a
  // window is the target you reach for while rigging, and one that opened
  // full-screen-sized would cover the editor it was made from.
  void setWindowSize(const PhVector2i &size);
  PhVector2i getWindowSize() const { return _windowSize; }

private:
  std::string _screen;
  bool _fullscreen = false;
  PhVector2i _windowSize{1280, 720};
};
