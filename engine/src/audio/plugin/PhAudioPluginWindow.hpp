#pragma once

#include "audio/plugin/PhAudioPlugin.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <optional>
#include <string>

/**
 * @brief A window with nothing in it but what a plugin puts there
 *
 * Main thread only. Hidden until it is shown. On Linux a plugin asks for more
 * than a window (an X11 one, and a loop of its own), which it is not given.
 */
class PhAudioPluginWindow {
public:
  struct Impl;

private:
  std::unique_ptr<Impl> _impl;

public:
  static bool isSupported();

  explicit PhAudioPluginWindow(const std::string &title);
  ~PhAudioPluginWindow();
  PhAudioPluginWindow(const PhAudioPluginWindow &) = delete;
  PhAudioPluginWindow &operator=(const PhAudioPluginWindow &) = delete;

  // An NSView* or an HWND; null when there is no display.
  void *parent() const;

  void show(PhAudioPluginSize size, bool resizable);
  void resize(PhAudioPluginSize size);
  void raise();
  bool isCloseRequested() const;
  // The size it was dragged to since the last time this was asked.
  std::optional<PhAudioPluginSize> resized();
};
