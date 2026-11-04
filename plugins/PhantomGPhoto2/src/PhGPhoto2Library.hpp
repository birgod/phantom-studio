#pragma once

#include <mutex>
#include <string>
#include <vector>

// Where libgphoto2 finds its camera drivers and port libraries. It reads these
// from the environment at each load. Before anything else asks it for anything.
void phGPhoto2UseLibraries(const std::string &camlibs,
                           const std::string &iolibs);
// The ones shipped beside this module. False when it is not in a bundle.
bool phGPhoto2UseBundledLibraries();

// libgphoto2 dlopens its drivers each time a list is loaded and opening a
// camera loads them too, and libltdl is not thread safe. Held around all of
// that, for as long as a camera takes to answer: up to its timeouts when it
// does not.
std::timed_mutex &phGPhoto2LoadMutex();

struct PhGPhoto2Found {
  // What an asset stores: "<model>@<USB port>", such as "Canon EOS 100D@3-7".
  // Canon bodies give no serial number on the bus, and libgphoto2's own
  // "usb:003,008" is renumbered at every replug.
  std::string id;
  std::string model;
  std::string port; // libgphoto2's, for opening it: "usb:003,008"
};

// What is connected now. Walks the bus; does not touch open cameras. A dropdown
// asks this, so it waits only a moment for a camera being opened and then
// answers with what it last saw.
std::vector<PhGPhoto2Found> phGPhoto2ListCameras();

// The USB port a "usb:BBB,DDD" sits on ("3-7.1"), which survives replugging
// into the same socket. Empty when libusb does not know it (a virtual camera).
std::string phGPhoto2UsbPortPath(const std::string &port);
