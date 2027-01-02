#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <string>

class PhSceneServer;
struct PhScenePicture;

// A canvas in a scene made for it, for a picture that is on none: what a camera
// sees, or what a Scene Flow has on (PhProgramLayerComponent). The window of a
// show without outputs shows one, and a movie of a flow without a canvas of its
// own is of one.
struct PH_API PhPictureCanvas {
  std::string sceneId;
  std::string canvasId; // the node's
  PhVector2f size;
  // What its scene is registered as, if it is.
  std::string name;

  // `isProgram`: with what the flow that plays has on, of which `picture` is
  // what it has on now. In its size and in how often it is another the canvas
  // is as that one; an empty one leaves it at 1280x720. The scene plays.
  static PhPictureCanvas make(PhSceneServer &scenes, const std::string &name,
                              const PhScenePicture &picture, bool isProgram);
};
