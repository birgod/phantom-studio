#pragma once

#include "PhApi.hpp"
#include "PhMlTypes.hpp"
#include <memory>
#include <string>
#include <string_view>
#include <vector>

class PhImage;
class PhMlSession;
class PhTensor;

// Finding things in a picture with a detector exported the way Megvii's YOLOX
// repository exports it (tools/export_onnx.py): the raw head, nothing decoded.
//
//   in   "images" [1, 3, S, S]: the picture shrunk into the square's top-left
//        corner, the rest 114, BGR 0..255 (phDetectorInput)
//   out  [1, N, 5 + C]: per anchor cx cy w h, objectness, C class scores --
//        the scores already through a sigmoid, the box not yet decoded: cx cy
//        are cells of the anchor's grid, w h the log of its size in cells
//
// N is the three grids of strides 8, 16 and 32, in that order (8400 for a
// 640 square). C is 80 for the COCO models.

struct PH_API PhDetection {
  // Pixels of the picture, (0, 0) its top-left corner.
  float x = 0.0f, y = 0.0f, width = 0.0f, height = 0.0f;
  int label = 0;
  // Objectness times the class's score.
  float score = 0.0f;
};

// The 80 COCO classes, in the models' order; "" past the end.
PH_API std::string_view phCocoLabel(int label);

// The picture a YOLOX detector is given: the RGB8 picture into the top-left of
// a `size` square padded with 114, BGR 0..255, NCHW, and the scale it was
// shrunk by.
PH_API std::shared_ptr<PhTensor> phDetectorInput(const PhImage &rgb, int size,
                                                 float &scale);

// The raw head's rows, decoded as Megvii's demo does: each anchor's best class,
// at least `minScore` sure (objectness times that class's score), of boxes
// overlapping more than `overlap` (intersection over union) only the most
// certain whatever their class, most certain first, in the picture's pixels
// (undone by `scale`).
PH_API std::vector<PhDetection>
phDecodeYolox(const PhTensor &output, int inputWidth, int inputHeight,
              float scale, float minScore = 0.3f, float overlap = 0.45f);

// Intersection over union of two boxes; 0 when either is empty.
PH_API float phDetectionOverlap(const PhDetection &a, const PhDetection &b);

/**
 * @brief A YOLOX detector on its own session
 *
 * Checks the model's shape once, then turns a picture into detections. One
 * session, so one thread at a time.
 */
class PH_API PhObjectDetector {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  explicit PhObjectDetector(std::unique_ptr<PhMlSession> session);
  ~PhObjectDetector();

  PhObjectDetector(const PhObjectDetector &) = delete;
  PhObjectDetector &operator=(const PhObjectDetector &) = delete;

  // Whether the model is one: a square picture in, [1, N, 5 + C] out, N the
  // three grids of that square.
  bool isValid() const;
  // Why not, when it is not.
  const std::string &problem() const;
  int inputSize() const;
  int classCount() const;

  // An RGB8 or RGBA8 picture; empty on failure.
  std::vector<PhDetection> detect(const PhImage &picture, float minScore = 0.3f,
                                  float overlap = 0.45f);
};
