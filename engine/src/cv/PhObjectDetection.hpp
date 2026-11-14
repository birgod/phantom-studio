#pragma once

#include "PhApi.hpp"
#include "PhMlTypes.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

class PhImage;
class PhMlSession;
class PhTensor;

// Finding things in a picture. Two kinds of detector are read, told apart by
// their inputs and outputs (no model is named in code):
//
// YOLOX, exported the way Megvii's repository exports it
// (tools/export_onnx.py): the raw head, nothing decoded.
//
//   in   "images" [1, 3, S, S]: the picture shrunk into the square's top-left
//        corner, the rest 114, BGR 0..255 (phDetectorInput)
//   out  [1, N, 5 + C]: per anchor cx cy w h, objectness, C class scores --
//        the scores already through a sigmoid, the box not yet decoded: cx cy
//        are cells of the anchor's grid, w h the log of its size in cells
//
// N is the three grids of strides 8, 16 and 32, in that order (8400 for a
// 640 square). C is 80 for the COCO models.
//
// The RT-DETR family (RT-DETRv2 / v4, D-FINE, DEIM), exported the way their
// tools/deployment/export_onnx.py exports it: the postprocessor in the graph.
//
//   in   "images" [N, 3, H, W]: the picture stretched to H x W -- no padding,
//        as they were trained and measured -- RGB 0..1
//        "orig_target_sizes" [N, 2] (int64): the (width, height) the boxes
//        are scaled to, here the picture's own
//   out  "labels" [N, Q] (int64), "boxes" [N, Q, 4] x0 y0 x1 y1 in those
//        pixels, "scores" [N, Q]: the Q (300) surest pairs of query and class,
//        surest first. Nothing to suppress: a query is one thing.
//
// The labels are the classes' indices (deploy mode does not remap them to
// COCO's category ids), so phCocoLabel reads both kinds.

enum class PhDetectorKind : uint8_t { Unknown, Yolox, Detr };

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

// The DETR export's three outputs as what was found: at least `minScore` sure,
// most certain first, in the pixels of the sizes it was given.
PH_API std::vector<PhDetection> phDecodeDetr(const PhTensor &labels,
                                             const PhTensor &boxes,
                                             const PhTensor &scores,
                                             float minScore = 0.3f);

// Intersection over union of two boxes; 0 when either is empty.
PH_API float phDetectionOverlap(const PhDetection &a, const PhDetection &b);

// Of boxes overlapping more than `overlap`, only the surest, whatever class
// each says; the surest first. What a DETR's queries want before a tracker
// takes them: one car can be both a car query and a truck query.
PH_API std::vector<PhDetection> phKeepSurest(std::vector<PhDetection> found,
                                             float overlap);

/**
 * @brief A detector (YOLOX or the RT-DETR family) on its own session
 *
 * Reads what the model is from its shape once, then turns a picture into
 * detections. One session, so one thread at a time.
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

  // Whether the model is one of the two kinds above.
  bool isValid() const;
  PhDetectorKind kind() const;
  // Why not, when it is not.
  const std::string &problem() const;
  // The picture's side the model takes (its width, for a DETR).
  int inputSize() const;
  // The classes it tells apart; 0 when the model does not say (a DETR).
  int classCount() const;

  // An RGB8 or RGBA8 picture; empty on failure. `overlap` is YOLOX's: a DETR
  // gives one box for one thing.
  std::vector<PhDetection> detect(const PhImage &picture, float minScore = 0.3f,
                                  float overlap = 0.45f);
};
