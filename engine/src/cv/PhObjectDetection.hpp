#pragma once

#include "math/PhVector.hpp"
#include "ml/PhMlTypes.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

class PhImage;
class PhMlSession;
class PhTensor;

// Finding things in a picture. Three kinds of detector are read, told apart by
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
//
// A DETR's bare head, as Hugging Face exports them (onnx-community's D-FINE,
// RT-DETR and RF-DETR for Transformers.js): no postprocessor in the graph.
//
//   in   one picture [N, 3, H, W]: stretched to H x W, RGB 0..1
//   out  [N, Q, C] logits for each query and class (through a sigmoid they
//        are the scores), and [N, Q, 4] boxes as the centre and size, 0..1
//        of the picture
//
// C is 80 for the COCO classes in order, or 91 (90, 92) for COCO's category
// ids, which RF-DETR keeps (1 a person, 3 a car, gaps where the 2014 list
// dropped some): those are read as the 80.

enum class PhDetectorKind : uint8_t { Unknown, Yolox, Detr, DetrHead };

// How a picture is fitted to the model's input. Each kind was trained one way
// (Native), which is usually the best; the other is there to be tried.
enum class PhDetectorResize : uint8_t {
  Native,    // YOLOX letterboxed, a DETR stretched
  Letterbox, // all of the picture, its aspect kept, in the top-left corner;
             // the rest grey (114)
  Stretch,   // all of the input, the aspect not kept
};

// How what was found -- by one model, or by several models, a mirrored
// picture and a part looked at again (PhDetectionPlan) -- comes down to one
// box for one thing. Class-blind: one car found as a car and as a truck is
// one thing.
enum class PhDetectionMerge : uint8_t {
  Nms,     // of boxes overlapping more than the overlap, the surest
  SoftNms, // each box's score lowered by how much a surer one overlaps it
           // (Gaussian, Bodla et al. 2017): neighbours kept, less sure
  Wbf,     // boxes overlapping more than the overlap averaged into one,
           // weighted by score (Solovyev et al. 2021): what several looks
           // agree on, surer than what one saw
};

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

// A bare DETR head's outputs as what was found: each query's surest class, at
// least `minScore` sure, most certain first, in the pixels of a picture
// width x height. With `cocoCategories`, class indices of COCO's category ids
// (C > 80) are read as the 80 and a category in neither is left out; without,
// a logit's index is its class.
PH_API std::vector<PhDetection>
phDecodeDetrHead(const PhTensor &logits, const PhTensor &boxes, int width,
                 int height, float minScore = 0.3f, bool cocoCategories = true);

// The index of COCO's category id among the 80 classes (phCocoLabel's), or -1
// for an id none of them has.
PH_API int phCocoIndexOfCategory(int categoryId);

// Soft-NMS, Gaussian: the surest first, each other box's score times
// exp(-overlap^2 / sigma) for each surer one; less than minScore is left out.
// Surest first.
PH_API std::vector<PhDetection> phSoftNms(std::vector<PhDetection> found,
                                          float sigma = 0.5f,
                                          float minScore = 0.1f);

// What one look found, and where it looked: a box whose centre is outside
// `region` is not one this look could have seen, so it does not count against
// it. `weight` is how much it is trusted next to the others.
struct PhDetectionLook {
  std::vector<PhDetection> found;
  float x = 0.0f, y = 0.0f, width = 0.0f, height = 0.0f;
  float weight = 1.0f;
};

// Weighted boxes fusion across looks, class-blind: boxes overlapping a fused
// box more than `overlap` join it, its corners their score-weighted mean, its
// class the one with the most score. Its score is their weighted mean score,
// times the share of the looks that could have seen it that did -- one look
// of two that saw something is half as sure. Less than minScore is left out.
// Surest first.
PH_API std::vector<PhDetection>
phFuseBoxes(const std::vector<PhDetectionLook> &looks, float overlap = 0.55f,
            float minScore = 0.1f);

class PhObjectDetector;

// What a picture is looked at with, and how what is found comes together.
struct PhDetectionPlan {
  float minScore = 0.1f;
  // Boxes overlapping more than this are one thing (NMS, WBF; YOLOX's own
  // NMS before a soft or a fused merge is not done).
  float overlap = 0.45f;
  PhDetectionMerge merge = PhDetectionMerge::Nms;
  float softSigma = 0.5f;
  // Also the picture mirrored left to right (test-time augmentation).
  bool flip = false;
  // A part of the picture looked at again on its own, filling the model's
  // input: fractions of the picture, min and max corners. The same corners
  // for none. Far things are larger there; boxes cut by its inner edges are
  // left to the whole picture's look.
  PhVector2f focusMin = PhVector2f(0.0f, 0.0f);
  PhVector2f focusMax = PhVector2f(0.0f, 0.0f);
  // Only the part, not the whole picture.
  bool focusOnly = false;
  // Lower-case class names kept, before merging; empty keeps all.
  std::vector<std::string> classes;
};

// Each detector on each look the plan asks for, merged as it asks: the most
// certain first, in the picture's pixels.
PH_API std::vector<PhDetection>
phDetect(const std::vector<PhObjectDetector *> &detectors,
         const PhImage &picture, const PhDetectionPlan &plan);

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

  // Whether the model is one of the kinds above.
  bool isValid() const;
  PhDetectorKind kind() const;
  // Why not, when it is not.
  const std::string &problem() const;
  // The picture's side the model takes (its width, for a DETR).
  int inputSize() const;
  // The classes it tells apart (of its output: 91 for COCO's category ids);
  // 0 when the model does not say (an RT-DETR export).
  int classCount() const;

  // Its classes' names by index (PhClassNames): those given, else those its
  // model's metadata names, else none -- COCO's. A bare DETR head with names
  // of its own has its logits read as those classes, not as COCO's category
  // ids.
  void setClassNames(std::vector<std::string> names);
  const std::vector<std::string> &classNames() const;

  // How a bare DETR head wants the picture's values: 0..1 (Hugging Face's
  // processors leave them so; the default), or less ImageNet's mean over its
  // deviation, for an export whose graph does not do that itself.
  void setImageNetValues(bool imageNet);
  bool imageNetValues() const;
  // The square a DETR whose export leaves the size free is given (its
  // preprocessor_config's: RF-DETR-S 512, -M 576); 0 is 640, what most are
  // trained at. A fixed size is the model's own whatever this says.
  void setFreeInputSize(int size);
  void setResize(PhDetectorResize resize);
  PhDetectorResize resize() const;

  // An RGB8 or RGBA8 picture; empty on failure. `overlap` is YOLOX's: a DETR
  // gives one box for one thing.
  std::vector<PhDetection> detect(const PhImage &picture, float minScore = 0.3f,
                                  float overlap = 0.45f);
};
