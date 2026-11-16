#pragma once

#include "PhAsioStream.hpp"

#include <memory>
#include <string>
#include <vector>

/**
 * @brief The Windows side of the plugin: installed drivers, and the one loaded
 *
 * A driver is an in-process COM object, and it is particular about where it
 * is used from: it is made, set up, started, stopped and let go on one
 * thread, and many of them expect that thread to pump window messages (their
 * settings window is theirs to run). The engine opens devices from whichever
 * thread asked -- startup, a settings edit, the watcher that notices a device
 * came back, the thread a lost device is closed on -- so this owns one thread
 * for the driver and takes every call there.
 *
 * One driver is loaded at a time. That is the driver model's own rule, not a
 * shortcut: its callbacks carry no pointer back to who is being called, and
 * drivers assume a single host. It is also the reason an interface's inputs
 * and outputs are one device here (PhAudioDirection::Duplex) -- recording
 * from a driver that is already playing means opening it once, both ways.
 */
class PhAsioHost {
private:
  struct Impl;
  std::shared_ptr<Impl> _impl;

public:
  PhAsioHost();
  ~PhAsioHost();

  PhAsioHost(const PhAsioHost &) = delete;
  PhAsioHost &operator=(const PhAsioHost &) = delete;

  // The drivers installed on this machine, by the name they are registered
  // under. That name is the device id: it is what the system keeps, and it
  // means the same driver on the next run.
  static std::vector<std::string> drivers();

  // Load a driver by that name. Null, with `error` saying why: not installed,
  // refused to start (its interface is not connected), or another driver is
  // already loaded. Letting go of what this returns unloads it.
  std::unique_ptr<PhAsioDriver> load(const std::string &name,
                                     std::string *error);

  // Show the loaded driver's own settings window. False when `name` is not
  // the driver that is loaded: showing another one's would mean loading it.
  bool showControlPanel(const std::string &name);
};
