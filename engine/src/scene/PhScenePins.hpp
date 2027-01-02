#pragma once

#include "reflection/PhApi.hpp"

#include <string>
#include <vector>

// What a scene has to be wired to another with (PhFlowSceneNode).
enum class PhScenePinKind {
  Canvas, // a picture it gives
  Camera, // likewise, as one of its cameras sees it
  Input,  // a Scene Input: a picture it takes
};

struct PH_API PhScenePin {
  PhScenePinKind kind = PhScenePinKind::Canvas;
  // What a picture is asked for by: the node of a canvas, the component of a
  // camera or an input.
  std::string objectId;
  std::string nodeId;
  std::string name;  // the node's
  std::string label; // "Scene / Canvas"
  // Of a camera, rather than one that throws its picture, or lays it flat.
  bool isSeenThrough = true;
};

// Of an open scene, as it last said: its canvases, then its cameras, the one it
// is seen through first, then its inputs. Any thread.
PH_API std::vector<PhScenePin> phPinsOfScene(const std::string &sceneId);

// Of a scene that is not open, out of its file. ⚠️ It reads all of it: on a
// loading thread. False when it cannot be read.
PH_API bool phPinsInFile(const std::string &file,
                         std::vector<PhScenePin> &pins);