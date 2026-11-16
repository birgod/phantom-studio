#pragma once

#include "math/PhQuaternion.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <string>
#include <vector>

// Cameras fixed to one another and looking outwards, related by what two of
// them see of the same place. Only how they are turned is solved: they are
// taken to share one point. They do not quite, so what is near the rig cannot
// line up everywhere, whatever is solved here (parallax), and this says how far
// out what it was shown is.

// Directions in the optical frames of two cameras, of any length, each pair
// said to be one place in the world. Some may be wrong.
struct PhRigRayPairs {
  int a = 0;
  int b = 0;
  std::vector<PhVector3f> inA;
  std::vector<PhVector3f> inB;
};

struct PhRigOptions {
  // Degrees by which a pair may miss and still be the same place. Below what
  // the rig's parallax makes of the scene, little agrees.
  float tolerance = 1.0f;
  // Pairs that have to agree before two cameras are believed to overlap.
  int fewestPairs = 8;
  int attempts = 500;
};

// What became of what two cameras were said to share.
struct PhRigOverlapReport {
  int a = 0;
  int b = 0;
  int pairs = 0;
  int agreed = 0;
  bool used = false;
  float rmsDegrees = 0.0f; // of those that agreed, once all are solved together
};

struct PhRigSolution {
  bool solved = false;
  std::string error;
  // Rig from camera, for each camera. The rig's frame is the first camera's.
  std::vector<PhQuaternionf> rotations;
  float rmsDegrees = 0.0f;
  int pairsUsed = 0;
  std::vector<PhRigOverlapReport> overlaps;
};

PH_API PhRigSolution
phSolveRigRotations(int cameraCount, const std::vector<PhRigRayPairs> &pairs,
                    const PhRigOptions &options = {});

// The mean colour two cameras have for the places they both see, 0 to 255.
struct PhRigOverlapColour {
  int a = 0;
  int b = 0;
  PhVector3f meanA = PhVector3f(0.0f, 0.0f, 0.0f);
  PhVector3f meanB = PhVector3f(0.0f, 0.0f, 0.0f);
  double count = 0.0;
};

// What to multiply each camera's channels by for them to agree where they
// overlap, staying near 1 so the whole does not drift darker or lighter.
PH_API std::vector<PhVector3f>
phSolveRigGains(int cameraCount,
                const std::vector<PhRigOverlapColour> &overlaps);
