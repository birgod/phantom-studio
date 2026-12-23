#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

// A desktop that lets its screen be captured, of the running test's own: a
// session bus, a portal on it (org.freedesktop.portal.ScreenCast) and a
// PipeWire with a screen to capture. What the person at it does is up to the
// test. The programs it needs are the machine's (dbus-daemon, pipewire).
class PhFakeDesktop {
public:
  PhFakeDesktop();
  ~PhFakeDesktop();
  // Why there is none, for a test to be skipped with; empty when it runs.
  const std::string &missing() const;

  enum class Person { Chooses, Cancels, Thinks };
  void setPerson(Person person);
  // How often the window to choose in was opened, and is open now.
  int timesAsked() const;
  bool isAsking() const;
  // Sessions that go on: something is being captured.
  int sessions() const;
  uint32_t cursorMode() const; // the last one asked for
  // Whether it gives a token to be asked with again.
  void setRemembers(bool remembers);
  // Ends every session, as the person can on the desktop.
  void endSessions();

  // The screen: `width` x `height`, of which the part from (x, y) on is what
  // is captured (a window in a larger buffer), and a picture on it, all in one
  // colour but for its first pixel, which is white. Waits until it is on its
  // way; false when nothing takes it.
  struct Picture {
    uint8_t red = 0, green = 0, blue = 0;
    int x = 0, y = 0, width = 0, height = 0; // 0: all of it
  };
  bool show(const Picture &picture);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
