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
 *
 * A name alone cannot tell two projectors of one model apart, so the connector
 * the screen was chosen on is written down beside it. The pair is what is
 * stored; what is chosen and shown is the screen's label (PhDisplay), which
 * says which of a model it is.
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

  // The screen this plays on, by its label: the name, told apart from others
  // of the same name. Choosing one writes down its name and its port. A name
  // that is not a label of anything attached -- a script naming a model, a
  // project from before ports were kept -- is taken as a name alone. The
  // primary display is the standing answer, so choosing it is also how a
  // screen assignment is undone.
  void setScreen(const std::string &screen);
  std::string getScreen() const;

  // What is stored: the screen's name, and the connector it was chosen on.
  // Set apart from each other, so a file can give them in any order.
  void setScreenName(const std::string &name);
  const std::string &getScreenName() const { return _screen; }
  void setScreenPort(const std::string &port);
  const std::string &getScreenPort() const { return _screenPort; }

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
  void assignScreen(const std::string &name, const std::string &port);

  std::string _screen; // empty: the primary display
  std::string _screenPort;
  bool _fullscreen = false;
  PhVector2i _windowSize{1280, 720};
};
