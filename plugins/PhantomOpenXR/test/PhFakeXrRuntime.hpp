#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

// What the fake runtime lets a test set and see. It is a real OpenXR runtime to
// the loader, reached by its manifest, so it sits in a library of its own: the
// test finds this in the copy the loader opened (phFakeXr, by dlsym).
struct PhFakeXrPicture {
  // Where the eye was said to be in the layer handed in, in OpenXR's axes...
  float position[3] = {0, 0, 0};
  float orientation[4] = {0, 0, 0, 1}; // x y z w
  // ...and what it took in.
  float angleLeft = 0, angleRight = 0, angleUp = 0, angleDown = 0;
  // Where that eye was located for this very frame, had the picture been new.
  float latest[3] = {0, 0, 0};
  float latestOrientation[4] = {0, 0, 0, 1};
  int width = 0;
  int height = 0;
  std::vector<uint8_t> rgba;
};

struct PhFakeXrFrame {
  uint64_t index = 0;
  PhFakeXrPicture eyes[2];
};

struct PhFakeXrControl {
  std::mutex mutex;
  // Set by the test.
  int64_t periodNs = 16'666'667;
  // How much of the head's time passes in a frame's: a picture one frame late
  // is this many frames behind the head.
  int clockScale = 1;
  int width = 640;
  int height = 480;
  bool keepPictures = true;
  bool offersSrgb = true;
  bool hasHeadset = true;
  bool loseSessionNow = false;
  float trigger[2] = {0, 0};
  float stick[2] = {0, 0};
  bool primaryRight = false;
  // Set by the runtime.
  std::vector<std::string> misuses;
  std::vector<PhFakeXrFrame> frames;
  uint64_t framesEnded = 0;
  uint64_t framesWithoutLayers = 0;
  uint64_t instancesMade = 0;
  float haptic[2] = {0, 0};
  uint64_t hapticsSent = 0;
  std::string lastBlendMode;
};

// Looked up by this name in the library the loader opened.
using PhFakeXrControlFunction = PhFakeXrControl *(*)();
