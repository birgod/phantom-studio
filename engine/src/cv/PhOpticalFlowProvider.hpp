#pragma once

#include "math/PhVector.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class PhImage;

// Optical flow is how far each part of one picture moved to be where it is in
// the next. A way of finding it is one of two kinds:
//   Dense   a motion for every pixel: a flow picture (RG32F, (dx, dy) in the
//           flow picture's own pixels, x right and y down as the picture)
//   Points  where each of some points went (Lucas-Kanade)
// A provider names the ways it has and makes a step for one: OpenCV's (DIS,
// Farneback, Lucas-Kanade) come with PhantomOpenCV, a network's (RAFT and its
// kind, an ONNX model) with the engine. What is done with the flow --
// colouring it, measuring it, following points through it -- is the engine's
// (PhOpticalFlow.hpp) and knows no library.
enum class PhFlowKind : uint8_t { Dense, Points };

// How much a way spends on a pair, where it has the choice (DIS's presets,
// Farneback's and Lucas-Kanade's pyramids).
enum class PhFlowQuality : uint8_t { Fast, Balanced, Fine };

struct PhFlowMethod {
  // Unique among every provider's: what an asset stores ("OpenCV DIS").
  std::string name;
  PhFlowKind kind = PhFlowKind::Dense;
  // The asset type its model is ("ModelResource"), and whether it needs one.
  std::string modelType;
  bool needsModel = false;
  std::string description;
};

// How a network wants the pictures' values (the ONNX way). RAFT takes them
// as they are and scales them itself.
enum class PhFlowModelValues : uint8_t {
  Auto,     // Byte
  Byte,     // 0..255
  Unit,     // 0..1
  Centered, // -1..1
};

struct PhFlowStepOptions {
  PhFlowQuality quality = PhFlowQuality::Balanced;
  // Points: the pixels a side of what each point is matched by, and the
  // pyramid's levels; 0 is the way's own.
  int window = 0;
  int levels = 0;
  // A network's values.
  PhFlowModelValues modelValues = PhFlowModelValues::Auto;

  bool operator==(const PhFlowStepOptions &) const = default;
};

// A dense way, ready to run. `previous` and `next` are RGB8 of one size;
// `flow` is made RG32F of that size. `continues` says `previous` is the last
// run's `next`, so a way that starts from the flow it found last (DIS,
// Farneback) may. False with the reason when it could not run.
//
// Run from one thread at a time.
class PhDenseFlowStep {
public:
  virtual ~PhDenseFlowStep() = default;
  virtual bool run(const PhImage &previous, const PhImage &next, bool continues,
                   PhImage &flow, std::string &error) = 0;
};

// A points way, ready to run: where each of `points` (pixels of `previous`)
// is in `next`, and whether it was found there. `previous` and `next` are
// RGB8 of one size.
//
// Run from one thread at a time.
class PhPointFlowStep {
public:
  virtual ~PhPointFlowStep() = default;
  virtual bool run(const PhImage &previous, const PhImage &next,
                   const std::vector<PhVector2f> &points,
                   std::vector<PhVector2f> &moved, std::vector<uint8_t> &found,
                   std::string &error) = 0;
};

// Called from any thread, several at once.
class PhOpticalFlowProvider {
public:
  virtual ~PhOpticalFlowProvider() = default;

  virtual std::string name() const = 0;
  virtual std::vector<PhFlowMethod> methods() const = 0;
  // A step of one of its ways with the model in `modelFile` (empty for a way
  // with none). Null with the reason when it cannot be made. A provider makes
  // only the kind its way is; the other answers null.
  virtual std::unique_ptr<PhDenseFlowStep>
  createDense(const std::string &method, const std::string &modelFile,
              const PhFlowStepOptions &options, std::string &error) = 0;
  virtual std::unique_ptr<PhPointFlowStep>
  createPoints(const std::string &method, const std::string &modelFile,
               const PhFlowStepOptions &options, std::string &error) {
    (void)method;
    (void)modelFile;
    (void)options;
    error = "'" + method + "' does not follow points.";
    return nullptr;
  }
};
