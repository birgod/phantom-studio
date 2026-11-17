#pragma once

#include "core/PhProvider.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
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
class PhOpticalFlowProvider : public PhProvider {
public:
  static constexpr std::string_view kKind = "opticalFlow";
  virtual ~PhOpticalFlowProvider() = default;

  virtual std::vector<PhFlowMethod> methods() const = 0;
  std::vector<std::string> offeredNames() const override {
    std::vector<std::string> names;
    for (const auto &method : methods())
      names.push_back(method.name);
    return names;
  }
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

// The ways of finding optical flow there are, from the providers registered
// (PhProviderServer). Safe from any thread.
PH_API std::vector<PhFlowMethod> phFlowMethods();
PH_API std::optional<PhFlowMethod> phFindFlowMethod(const std::string &name);
PH_API std::vector<std::string> phFlowMethodNames();
// The first way of `kind` that needs no model; empty when there is none.
PH_API std::string phDefaultFlowMethod(PhFlowKind kind);
// Steps of the way of this name, held as long as the caller likes: when the
// provider goes (its plugin unloading) the step inside is destroyed and this
// answers that it is gone. Null with the reason when there is no such way or
// it cannot be made. A dense way follows points too (through its flow).
PH_API std::unique_ptr<PhDenseFlowStep>
phCreateDenseFlow(const std::string &method, const std::string &modelFile,
                  const PhFlowStepOptions &options, std::string &error);
PH_API std::unique_ptr<PhPointFlowStep>
phCreatePointFlow(const std::string &method, const std::string &modelFile,
                  const PhFlowStepOptions &options, std::string &error);
