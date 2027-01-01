#pragma once

#include "reflection/PhApi.hpp"
#include "settings/PhSettings.hpp"

#include <memory>
#include <string>
#include <vector>

class PhInputServer;

// Keys and pointers read from the operating system rather than from a window:
// what System scope means. Each platform has its own way, and none of them is
// SDL's or Qt's -- both only hear what is sent to their own windows.
//
//   Linux    evdev (/dev/input/event*): the same under X11 and Wayland, which
//            gives a client no other way. Needs the "input" group.
//   Windows  Raw Input with RIDEV_INPUTSINK. Needs nothing, and cannot grab.
//   macOS    a listen-only CGEventTap, behind the Input Monitoring permission.
//            Cannot grab, nor tell one device from another.
//
// A backend reads on its own thread and submits to the input server at System
// scope. It observes: what is typed still reaches the application in front --
// except on devices named in PhInputSettings::grabDevices, which it takes for
// itself.
class PH_API PhGlobalInput {
public:
  virtual ~PhGlobalInput() = default;

  // Start reading. False, with the reason, when it cannot (no permission, no
  // devices, not this platform).
  virtual bool start(std::string &whyNot) = 0;
  virtual void stop() = 0;

  // The keyboards and pointers being read, by name. None on macOS, which has
  // them merged by the time they are heard.
  virtual std::vector<std::string> deviceNames() const = 0;
  // Take these devices away from everything else (named as deviceNames()
  // does); the rest are only observed. Linux only: elsewhere every device is.
  virtual void setGrabbed(std::vector<std::string> names) = 0;

  // This platform's backend, feeding `server`; null where there is none.
  static std::unique_ptr<PhGlobalInput> create(PhInputServer &server);
};

// Whether this machine reads input from the whole operating system.
//
// User scope and off by default: with it on, every key typed anywhere on the
// machine reaches the engine -- passwords typed into another program
// included. So it is a decision made at the machine, by the person at it: a
// project cannot turn it on, and neither can a remote caller (the switch is
// LocalOnly).
class PH_API PhInputSettings : public PhSettings {
public:
  bool globalInput = false;
  // Devices taken away from the rest of the system while global input runs,
  // by name (InputServer.globalInputDevices). A grabbed keyboard types
  // into nothing else: name only a device that is the show's own (a numpad
  // used as a control surface, a second mouse). Linux only.
  std::vector<std::string> grabDevices;

  // The devices there are now, for a dropdown; none until it runs.
  std::string deviceOptions() const;

  void applied() override;
};
