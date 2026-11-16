#pragma once

#include "math/PhCameraIntrinsics.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// Two views of the same places and nothing else: no board, no model, no known
// point. What is left to know is how one view stands to the other, and, if a
// lens is partly unknown, that too. A projector is a view (it is a camera run
// backwards), so a camera and a projector, or two cameras that saw the same
// projector pixels, are both two views.
//
// Two views say nothing of size: the distance between them is given.

// q^T F p = 0 for each place, p in the first picture and q in the second, in
// pixels. Most of the pairs have to agree to within `tolerance` pixels; those
// that do are the inliers.
struct PH_API PhFundamentalFit {
  bool found = false;
  std::string error;
  PhMatrix3f F = PhMatrix3f::Identity();
  std::vector<uint8_t> inliers;
  size_t inlierCount = 0;
  double rms = 0.0; // pixels, over the inliers
  // A flat surface, seen from two places, fits a homography as well as it fits
  // this: it then says nothing of depth, and nothing of a lens.
  bool flat = false;
};
// RANSAC stops before `attempts` once what it has is all but certainly the best
// (phRansacAttempts at 99.9%).
PH_API PhFundamentalFit phFitFundamental(const std::vector<PhVector2f> &first,
                                         const std::vector<PhVector2f> &second,
                                         float tolerance = 1.5f,
                                         int attempts = 400);

// How many random samples of `sampleSize` RANSAC needs for one of them, with
// `confidence`, to be all inliers when `inlierShare` of the data are:
// log(1 - confidence) / log(1 - share^size).
PH_API int phRansacAttempts(double inlierShare, int sampleSize,
                            double confidence = 0.999);

struct PhTwoViewOptions {
  // The first view's lens, known. The second's: known except for what is
  // solved, and its size is the size of its pictures.
  PhCameraIntrinsics first;
  PhCameraIntrinsics second;
  bool solveFocal = false;   // the second's focal length (square pixels)
  bool solveCentreY = false; // the second's centre, up and down: a lens shift
  // Metres between the two views' centres: what gives the answer its size.
  float baseline = 1.0f;
  float tolerance = 1.5f; // pixels
  // How uncertain what is solved may be, and still be given: of the focal
  // length as a share of it, of the centre in pixels as a share of the height.
  float mostUncertainty = 0.01f;
};

struct PhTwoViewSolution {
  bool solved = false;
  std::string error;
  PhCameraIntrinsics second;
  PhMatrix4f secondFromFirst = PhMatrix4f::Identity(); // optical frames
  double rms = 0.0; // pixels, of the pairs that agree
  size_t inliers = 0;
  size_t pairs = 0;
  // One standard deviation of what was solved: a share of the focal length,
  // and pixels of the centre.
  double focalUncertainty = 0.0;
  double centreUncertainty = 0.0;
};

// `first` and `second` are pixels of the same places in each view, as seen
// (with each lens's bending). The places have to stand out of a plane: a flat
// wall seen from two places does not say where they are.
PH_API PhTwoViewSolution phSolveTwoViews(const std::vector<PhVector2f> &first,
                                         const std::vector<PhVector2f> &second,
                                         const PhTwoViewOptions &options);
