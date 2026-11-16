#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

// A display as the kernel's mode setting (DRM) drives it: a connector with
// something lit on it, and the CRTC that scans it out.
struct PhDrmOutput {
  // The device ("/dev/dri/card1") and the connector on it ("HDMI-A-1").
  std::string card;
  std::string connector;
  // The CRTC scanning it out, and its place among the device's: what a blank
  // is waited for by.
  uint32_t crtcId = 0;
  uint32_t pipe = 0;
  // Where the CRTC reads from in its framebuffer, and the size of its mode.
  // Under X11 that is where the display sits on the desktop, in pixels. A
  // Wayland compositor gives every output a framebuffer of its own, and the
  // position says nothing.
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;
};

// What the window system says of a display, to find its output by.
struct PhDrmDisplayHint {
  // The connector's name, where the window system gives it.
  std::string connector;
  // The display's place on the desktop in pixels, where the window system
  // lays the desktop out in one framebuffer. Zero-sized otherwise.
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;
};

/**
 * @brief The vertical blanks of one display, on Linux
 *
 * What IDXGIOutput::WaitForVBlank is on Windows: the display's own refresh,
 * for PhDisplayClock to time scenes by. The kernel is asked directly, and
 * answers any process that may open the device -- the compositor that owns
 * the display need not know. So it is the same under Wayland, under X11, and
 * with no window system at all (SDL's KMSDRM).
 *
 * The kernel also says when each blank was, in the time PhFrameStamp::now()
 * counts: how late this thread woke up for it does not enter into it.
 *
 * ⚠️ Which output a display is has to be known, not guessed. Two projectors
 * of one model in one mode differ in nothing but their name, and a clock
 * locked to the wrong one has the right rate at the wrong phase -- which
 * looks like working. So a display that more than one output could be gets
 * no clock (match).
 */
class PH_API PhDrmVBlank {
public:
  // Every output with a display lit on it, on every device that can be
  // opened. Empty where there is none: not Linux, no access to the devices,
  // a driver that does not set modes through the kernel.
  static std::vector<PhDrmOutput> outputs();
  // Which of `outputs` the display described by `hint` is, or -1 when none
  // is or more than one could be. By the connector's name if there is one;
  // otherwise by its place on the desktop; and when the window system says
  // neither, or a place no output is at, it is the only output there is or
  // it is not known.
  static int match(std::span<const PhDrmOutput> outputs,
                   const PhDrmDisplayHint &hint);
  // The output showing the display a window (an SDL_Window *) is on.
  static std::optional<PhDrmOutput> outputForWindow(void *sdlWindow);

  // Null when the device cannot be opened or does not report blanks.
  static std::unique_ptr<PhDrmVBlank> open(const PhDrmOutput &output);
  ~PhDrmVBlank();

  PhDrmVBlank(const PhDrmVBlank &) = delete;
  PhDrmVBlank &operator=(const PhDrmVBlank &) = delete;

  // Waits for the next blank, `timeoutMs` at the longest, and returns when it
  // was in PhFrameStamp::now() nanoseconds. Zero when none came: the display
  // is off or gone. One thread's.
  int64_t wait(int timeoutMs);

private:
  PhDrmVBlank();
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
