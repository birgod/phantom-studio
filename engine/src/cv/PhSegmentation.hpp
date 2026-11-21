#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class PhImage;
class PhMlSession;
class PhTensor;

// What each pixel of a picture is. Two kinds of model are read, told apart by
// their inputs and outputs (no model is named in code):
//
// An instance model, as torchvision exports Mask R-CNN (torch.onnx.export of
// maskrcnn_resnet50_fpn / _v2): its resizing in the graph.
//
//   in   [3, H, W] RGB 0..1, the picture as it is
//   out  boxes [N, 4] x0 y0 x1 y1 in its pixels, labels [N] (integers: COCO's
//        category ids, 0 the background), scores [N], masks [N, 1, H, W]
//        0..1 over the picture
//
// A semantic model, as torchvision's segmentation models (LRASPP, DeepLabV3,
// FCN: their "out") and Hugging Face's (SegFormer's logits) export:
//
//   in   [1, 3, H, W] RGB less ImageNet's mean over its deviation
//   out  [1, C, h, w] each class's score at each place; h, w any (SegFormer's
//        are a quarter of the picture's)
//
// A semantic model tells what, not which: each connected piece of one class
// is a segment, so two people touching are one. Where there is depth, they
// come apart in 3D (PhObjects3d).

enum class PhSegmenterKind : uint8_t { Unknown, Instances, Semantic };

struct PhSegment {
  // The class's index: of the model's names, else COCO's 80.
  int label = 0;
  float score = 0.0f;
  // Around its pixels, in the picture's pixels.
  float x = 0.0f, y = 0.0f, width = 0.0f, height = 0.0f;
  uint32_t pixels = 0;
};

struct PH_API PhSegmentation {
  int width = 0, height = 0;
  // Surest first.
  std::vector<PhSegment> segments;
  // Per pixel, rows from the top: its segment's index + 1, 0 for none.
  std::vector<uint16_t> at;

  // The segment pixel (x, y) is in, -1 for none or outside.
  int segmentAt(int x, int y) const;
};

// An instance model's outputs as a segmentation of a width x height picture:
// at least `minScore` sure, a pixel on several masks given to the surest.
// With `cocoCategories`, labels are COCO's category ids, read as the 80 (one
// in neither left out); without, a label is the class's index.
PH_API PhSegmentation phSegmentsOfMasks(const PhTensor &boxes,
                                        const PhTensor &labels,
                                        const PhTensor &scores,
                                        const PhTensor &masks, int width,
                                        int height, float minScore = 0.5f,
                                        bool cocoCategories = true);

// A semantic model's scores [1, C, h, w] as a segmentation of a width x height
// picture (scaled smoothly when h, w differ): each pixel the class scoring
// highest, unless it is `background` (-1 for none); each connected piece of
// one class of at least `minPixels` a segment, its score the class's mean
// probability over it, kept when at least `minScore`.
PH_API PhSegmentation phSegmentsOfClasses(const PhTensor &scores, int width,
                                          int height, int background,
                                          float minScore = 0.5f,
                                          uint32_t minPixels = 64);

// `picture` with each segment tinted in its class's colour
// (phObjectLabelColour of its name in `names`, PhClassNames) and outlined, as
// RGBA8.
PH_API std::shared_ptr<PhImage>
phPaintSegments(const PhImage &picture, const PhSegmentation &segmentation,
                const std::vector<std::string> &names = {});

// Each pixel's class index + 1 (0 for none, 255 for any past 254), as R8: what
// a shader or a mask input takes.
PH_API std::shared_ptr<PhImage>
phSegmentLabels(const PhSegmentation &segmentation);

/**
 * @brief A segmentation model (instance or semantic) on its own session
 *
 * Reads what the model is from its shape once, then turns a picture into a
 * segmentation. One session, so one thread at a time.
 */
class PH_API PhSegmenter {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  explicit PhSegmenter(std::unique_ptr<PhMlSession> session);
  ~PhSegmenter();

  PhSegmenter(const PhSegmenter &) = delete;
  PhSegmenter &operator=(const PhSegmenter &) = delete;

  bool isValid() const;
  PhSegmenterKind kind() const;
  // Why not, when it is not.
  const std::string &problem() const;
  // A semantic model's classes; 0 for an instance model.
  int classCount() const;

  // Its classes' names by index (PhClassNames): those given, else those in
  // its metadata, else none -- COCO's for an instance model, "class N" for a
  // semantic one. A semantic model's class named "background" is no segment.
  void setClassNames(std::vector<std::string> names);
  const std::vector<std::string> &classNames() const;

  // A semantic model with its picture's size left free is given the picture
  // with its longer side this (0: 640); one of a fixed size, that size.
  void setInputSize(int longerSide);

  // An RGB8 or RGBA8 picture (others are converted); empty on failure.
  PhSegmentation segment(const PhImage &picture, float minScore = 0.5f,
                         uint32_t minPixels = 64);
};

// Only the segments of `classes` (lower-case names; empty keeps all), named
// by `names` (PhClassNames; empty for COCO's), the rest's pixels none.
PH_API void phKeepClasses(PhSegmentation &segmentation,
                          const std::vector<std::string> &classes,
                          const std::vector<std::string> &names);
