#pragma once

#include "cv/PhFaceAnalysis.hpp"
#include "cv/PhFaceProvider.hpp"
#include "math/PhCameraIntrinsics.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class PhImage;

// From pictures to faces that keep who they are: the ways a tracker or a node
// was told to use, run in turn; the faces followed from one picture to the
// next; and the people they are told apart from. No device or asset in here.

// ── People ────────────────────────────────────────────────────────────────

// One look at someone, as a recogniser saw it: what a tracker stores for each
// person it was shown, a few for each.
struct PhFacePerson {
  std::string name;
  std::string space; // the recogniser (PhFace::descriptorSpace)
  std::vector<float> descriptor;

  bool operator==(const PhFacePerson &) const = default;
};

PH_API float phFaceDistance(const std::vector<float> &a,
                            const std::vector<float> &b, PhFaceMetric metric);

struct PhFaceMatch {
  std::string person;
  float distance = 0.0f;
};

// The person whose look is nearest a descriptor, among those seen by the same
// recogniser, when they are nearer than `threshold`.
PH_API std::optional<PhFaceMatch>
phIdentifyFace(const std::vector<float> &descriptor, const std::string &space,
               PhFaceMetric metric, float threshold,
               const std::vector<PhFacePerson> &people);

// ── The ways, in turn ──────────────────────────────────────────────────────

struct PhFaceSettings {
  // Way names (phFaceMethods) and their model files. An empty detector is the
  // first there is that needs no model; empty landmarks and recogniser are
  // none.
  std::string detector;
  std::string detectorModel;
  std::string landmarker;
  std::string landmarkModel;
  std::string recogniser;
  std::string recogniserModel;
  // Fewer than this sure are left out, on the detector's own scale.
  float minScore = 0.0f;
  // The largest so many; 0 is all.
  int maxFaces = 0;
  // The smallest face to look for, pixels across; 0 is the detector's own.
  int smallestFace = 0;

  bool operator==(const PhFaceSettings &) const = default;
};

// The steps the settings name, made when they change (and again a second
// after they could not be, for a plugin that loads later). Run from one
// thread at a time.
class PH_API PhFacePipeline {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhFacePipeline();
  ~PhFacePipeline();

  // False with the reason when a step named cannot be made.
  bool configure(const PhFaceSettings &settings, std::string &error);

  // The faces in a picture with their points, the largest first. False with
  // the reason when the detector could not run (no faces is true).
  bool detect(const PhImage &picture, std::vector<PhFace> &faces,
              std::string &error);
  // A descriptor for each face given. False with the reason when there is no
  // recogniser, or it could not run.
  bool describe(const PhImage &picture, std::vector<PhFace> &faces,
                std::string &error);

  bool canDescribe() const;
  // The recogniser's way: its measure and threshold.
  std::optional<PhFaceMethod> recogniser() const;
  // The detector the settings came to ("dlib HOG" for an empty one).
  std::string detectorName() const;
};

// ── From picture to picture ────────────────────────────────────────────────

struct PhFaceTrackerOptions {
  // How much jitter is taken out of the boxes and points, 0 to 1.
  float smoothing = 0.5f;
  // Seconds a face may go unseen and still be the same one when it comes back.
  float lostAfter = 0.5f;
  // Seconds between looks at who a face is, once it has been looked at.
  float recheckEvery = 2.0f;
};

// Follows faces: the same id for the same face while it is in view, its box
// and points steadied, and who it is carried from the last time a recogniser
// looked.
class PH_API PhFaceTracker {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhFaceTracker();
  ~PhFaceTracker();

  void setOptions(const PhFaceTrackerOptions &options);

  // The faces of a new picture, taken at `timeNs`, as the faces followed:
  // each with its id, steadied, and with who it was last found to be.
  std::vector<PhFace> follow(std::vector<PhFace> faces, int64_t timeNs);

  // Which of the faces follow() last returned want a recogniser's look now:
  // a new one, and one not looked at for recheckEvery.
  std::vector<size_t> wantLooking(int64_t timeNs) const;
  // What a recogniser made of those faces (described), and who they are.
  // Updates the faces follow() last returned, and `faces` with them.
  void looked(std::vector<PhFace> &faces, const std::vector<size_t> &which,
              const std::vector<PhFace> &described, PhFaceMetric metric,
              float threshold, const std::vector<PhFacePerson> &people,
              int64_t timeNs);

  // Forgets every face, to start again.
  void reset();
};

// The face that a single-face output (expressions, a head) follows: the
// largest.
PH_API const PhFace *phMainFace(const std::vector<PhFace> &faces);
