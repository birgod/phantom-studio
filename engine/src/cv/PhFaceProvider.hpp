#pragma once

#include "core/PhProvider.hpp"
#include "device/sensor/PhFaces.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

class PhImage;

// Finding faces is three steps, each one a way a library has of doing it:
//   Detect     where the faces are (dlib's HOG, OpenCV's YuNet)
//   Landmarks  the points on each (dlib's shape predictor)
//   Describe   what each looks like, to tell people apart (dlib's ResNet,
//              OpenCV's SFace)
// A provider (a plugin) names the ways it has and makes a step for one. The
// engine runs the steps in order and does the rest itself -- following faces,
// their expressions, how the head is turned, who it is.
enum class PhFaceStage : uint8_t { Detect, Landmarks, Describe };

// How two descriptors are compared.
enum class PhFaceMetric : uint8_t {
  Euclidean, // distance; the same person below the threshold
  Cosine,    // 1 - cosine similarity; the same person below the threshold
};

struct PhFaceMethod {
  // Unique among every provider's: what an asset stores ("dlib HOG").
  std::string name;
  PhFaceStage stage = PhFaceStage::Detect;
  // The asset type its model file is (a type name, "DlibModelResource",
  // "ModelResource"), and whether it needs one. A way with none of its own
  // (dlib's HOG detector) leaves the type empty.
  std::string modelType;
  bool needsModel = false;
  std::string description;
  // Describe only: the measure, and the distance under which two faces are
  // the same person.
  PhFaceMetric metric = PhFaceMetric::Euclidean;
  float threshold = 0.0f;
};

// What a step is asked to look for, whatever the way.
struct PhFaceStepOptions {
  // The smallest face, in pixels across, to be found; 0 is the way's own
  // least. A detector that cannot see faces that small enlarges the picture
  // (and takes longer).
  int smallestFace = 0;

  bool operator==(const PhFaceStepOptions &) const = default;
};

// One way, ready to run. A detector replaces `faces` with what it found; a
// landmarker and a recogniser fill in each face they are given (one they cannot
// do is left as it was). `image` is RGB8. False with the reason when it could
// not run at all.
//
// Run from one thread at a time.
class PhFaceStep {
public:
  virtual ~PhFaceStep() = default;
  virtual bool run(const PhImage &image, std::vector<PhFace> &faces,
                   std::string &error) = 0;
};

// Called from any thread, several at once.
class PhFaceProvider : public PhProvider {
public:
  static constexpr std::string_view kKind = "face";
  virtual ~PhFaceProvider() = default;

  virtual std::vector<PhFaceMethod> methods() const = 0;
  std::vector<std::string> offeredNames() const override {
    std::vector<std::string> names;
    for (const auto &method : methods())
      names.push_back(method.name);
    return names;
  }
  // A step of one of its methods with the model in `modelFile` (empty for a
  // way with none). Null with the reason when it cannot be made (the file is
  // not that kind of model).
  virtual std::unique_ptr<PhFaceStep>
  createStep(const std::string &method, const std::string &modelFile,
             const PhFaceStepOptions &options, std::string &error) = 0;
};

// The ways of finding faces there are, from the providers registered
// (PhProviderServer). Safe from any thread.
PH_API std::vector<PhFaceMethod> phFaceMethods(PhFaceStage stage);
PH_API std::optional<PhFaceMethod> phFindFaceMethod(const std::string &name);
PH_API std::vector<std::string> phFaceMethodNames(PhFaceStage stage);
// A step of the way of this name, held as long as the caller likes: when its
// provider goes (its plugin unloading) the step inside is destroyed, and this
// answers that it is gone. Null with the reason when there is no such way or
// it cannot be made.
PH_API std::unique_ptr<PhFaceStep>
phCreateFaceStep(const std::string &method, const std::string &modelFile,
                 const PhFaceStepOptions &options, std::string &error);
