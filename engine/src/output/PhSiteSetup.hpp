#pragma once

#include "reflection/PhApi.hpp"
#include "settings/PhSettings.hpp"

#include <memory>
#include <string>
#include <vector>

class PhArchive;

// A value this machine has otherwise than the show came with.
struct PhSiteChange {
  std::string target; // the id of the output device or the component
  std::string property;
  std::string value; // as JSON

  bool operator==(const PhSiteChange &) const = default;
};

// Never the project's: the same show hangs differently in every room. Beside
// it and not in it, a new version of the show finds it again.
class PH_API PhSiteSettings : public PhSettings {
public:
  std::vector<PhSiteChange> changes;
};

// What is set up where a show runs, without a way to change the show: which
// screen or device each output is on, the shape and the blending of what a
// projector throws, and where the sound comes out. Nothing else can be reached
// through it.
//
// While it lives, the scenes that open get what this machine said before, and
// a page in a browser on this machine shows it and changes it. All of it is on
// the engine's thread.
class PH_API PhSiteSetup {
public:
  PhSiteSetup();
  ~PhSiteSetup();
  PhSiteSetup(const PhSiteSetup &) = delete;
  PhSiteSetup &operator=(const PhSiteSetup &) = delete;

  // What there is to set, of the scenes that are open:
  // { outputs: [{ id, name, type, isChanged, options: [..], screen,
  //               fullscreen, windowSize } or { .., deviceId }],
  //   shapes: [{ id, name, scene, isChanged, size, warp }],
  //   blends: [{ id, name, scene, isChanged, size, widthLeft, .. }],
  //   sound: { device, devices: [{ id, name }] } }
  PhArchive describe() const;

  // Sets one of them. `keep` writes it down for the next start: not while a
  // hand is still dragging it. False, and why, for what is not to be set here.
  bool set(const std::string &target, const std::string &property,
           const PhArchive &value, bool keep, std::string &why);
  // As the show came.
  void reset(const std::string &target);

  // Serves the page to this machine and to no other; its address, which has a
  // key in it. Empty, and why, when it cannot.
  std::string serve(std::string &why);
  // The page in this machine's browser.
  void open();
  // open() when Ctrl+F10 is pressed on one of the show's windows.
  void listenForKey();

private:
  struct Impl;
  std::shared_ptr<Impl> _impl;
};
