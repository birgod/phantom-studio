#pragma once

#include "PhApi.hpp"
#include <cstdint>
#include <string>

// Where an output physically lands on this machine.
//
// This is the whole of what settings still hold about an output. What goes out
// and how it is laid out is the output layout scene's job -- a canvas is a
// target surface and what is placed on it is what that device shows -- so the
// only thing left to record is the part a scene must not carry: a display index
// or a capture card is true of one computer, and committing it would send the
// show to the wrong screen on everyone else's.
struct PhOutputBinding {
  // The canvas node's id. Not its name: renaming a canvas must not move the
  // show to another screen.
  std::string output;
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
