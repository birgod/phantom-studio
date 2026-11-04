#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>

struct PhVideoFrame;

// When and where a picture was drawn, carried by the texture holding it.
//
// A picture travels: a 3D camera draws into a render texture, a canvas shows
// that, another canvas shows the canvas, an output sends the last one. Each
// step stamps what it drew, and keeps the stamp of the oldest picture it was
// made from as its origin -- so whatever comes out at the end can say which
// frame of which scene it began as, and how long ago. That is what the output
// statistics are made of: the delay from origin to screen, and an origin frame
// shown twice or never.
struct PhFrameStamp {
  // The scene that drew this, the step it drew it in, and when (steady clock,
  // nanoseconds).
  std::string sceneId;
  uint64_t step = 0;
  int64_t timeNs = 0;
  // Where the picture began: this one, or the picture this one was made from.
  std::string originSceneId;
  uint64_t originStep = 0;
  int64_t originTimeNs = 0;
  // The live picture this one was drawn to lie over (PhScene3d::getPlate): CG
  // and the camera's own frame have to go out together, so the CG carries it.
  // Null when it was drawn for no picture. Whoever shows the CG shows this
  // behind it, and a late CG brings its frame late with it instead of landing
  // on a newer one.
  std::shared_ptr<const PhVideoFrame> plate;
  uint64_t plateSequence = 0;
  int64_t plateTimeNs = 0;

  bool isValid() const { return timeNs != 0; }

  static int64_t now() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
  }

  // A picture drawn now in `sceneId`'s `step` from nothing older.
  static PhFrameStamp drawn(const std::string &sceneId, uint64_t step) {
    PhFrameStamp stamp;
    stamp.sceneId = sceneId;
    stamp.step = step;
    stamp.timeNs = now();
    stamp.originSceneId = sceneId;
    stamp.originStep = step;
    stamp.originTimeNs = stamp.timeNs;
    return stamp;
  }

  // The same, made from `source`: it inherits the source's origin.
  static PhFrameStamp drawnFrom(const std::string &sceneId, uint64_t step,
                                const PhFrameStamp &source) {
    PhFrameStamp stamp = drawn(sceneId, step);
    if (source.isValid()) {
      stamp.originSceneId = source.originSceneId;
      stamp.originStep = source.originStep;
      stamp.originTimeNs = source.originTimeNs;
      stamp.plate = source.plate;
      stamp.plateSequence = source.plateSequence;
      stamp.plateTimeNs = source.plateTimeNs;
    }
    return stamp;
  }
};
