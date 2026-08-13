#pragma once

#include "PhApi.hpp"
#include "PhOutputLayout.hpp"
#include <cstdint>
#include <string>

// What feeds an output. Only a canvas is implemented; a camera or a render
// texture is another value here, not another shape.
enum class PhOutputSourceKind {
  Canvas, // a 2D canvas node's master texture
};

// Which picture an output carries, named so it survives save and load: the
// scene by asset path, the object by its id (both stable, unlike a runtime
// scene id). Nothing is resolved here -- the scene may not even be open.
struct PhOutputSource {
  PhOutputSourceKind kind = PhOutputSourceKind::Canvas;
  std::string scene;    // scene asset path
  std::string objectId; // node id within that scene
};

// One output as the project defines it: what goes out, through what kind of
// target, laid out how.
//
// Which physical device it lands on is deliberately absent. A display index or
// a capture card is a fact about one machine, so it lives in PhOutputBindings
// (User scope) keyed by `name`; committing it would send the show to the wrong
// screen on everyone else's computer.
struct PhOutputConfig {
  // Unique and user-visible. It is the key bindings refer to, so renaming an
  // output means rebinding it.
  std::string name;
  // Registered target type ("window", or a plugin's).
  std::string targetType = "window";
  // Which instance of that target this shares. Outputs naming the same target
  // composite into it: several canvases in one stream, or one video wall. Empty
  // means the output's own name, i.e. a target of its own. Ignored by targets
  // that occupy a screen -- those group by display, which is a binding.
  std::string targetName;
  PhOutputSource source;
  PhOutputLayout layout;
  // Which mix this output carries, for targets that take sound (NDI, SDI).
  // Empty means the master mix -- the same thing the speakers get. A separate
  // bus is what lets the programme go out while the desk monitors something
  // else.
  std::string audioBus;
  bool enabled = true;
};

// Where an output physically lands on this machine.
struct PhOutputBinding {
  std::string output; // PhOutputConfig::name
  // SDL_DisplayID. Only meaningful within one run: SDL numbers displays as it
  // enumerates them, so the id that named the right screen yesterday can name
  // another one today.
  uint32_t display = 0;
  // Which screen that was, in terms that outlive a restart. Written alongside
  // the id and preferred over it when the two disagree -- otherwise an output
  // put on the projector comes back on the desk monitor.
  std::string displayName;
  bool fullscreen = false;
  int width = 1280;
  int height = 720;
  // Device selection for targets that address hardware or a network endpoint
  // (a capture card, an interface). Empty means the target's own default.
  std::string deviceId;
};
