#pragma once

#include "math/PhRect.hpp"

#include <memory>
#include <string>
#include <vector>

class PhImage;

// Box tracking: following one thing through pictures, given the box it is in
// at the start -- a hand-drawn region, a face or a person found once. Where
// optical flow says how every part moved, a box tracker learns what the thing
// looks like and finds it again, through a turn, a change of size, a moment
// half hidden. A provider names the ways it has and makes a step for one:
// OpenCV's (MIL, KCF, CSRT, and the networks ViT and Nano) come with
// PhantomOpenCV.
struct PhBoxMethod {
  // Unique among every provider's: what a node stores ("OpenCV CSRT").
  std::string name;
  // What each of its model files is, in order ("backbone", "head" for
  // NanoTrack); empty for a way with none.
  std::vector<std::string> models;
  // The asset type its models are ("ModelResource").
  std::string modelType;
  // Whether it says how sure it is (a network's score, 0..1); a way that does
  // not only says found or lost.
  bool scores = false;
  std::string description;
};

// A way, ready to run. Pictures are RGB8; boxes in their pixels.
//
// Run from one thread at a time.
class PhBoxTrackerStep {
public:
  virtual ~PhBoxTrackerStep() = default;
  // Learns what is in `box`, to follow from the next picture.
  virtual bool start(const PhImage &picture, const PhRectf &box,
                     std::string &error) = 0;
  // Where it is in this picture: `box` moved, `found` false when the way
  // lost it, `score` how sure (-1 for a way that does not say). False with
  // the reason when it could not run at all.
  virtual bool follow(const PhImage &picture, PhRectf &box, float &score,
                      bool &found, std::string &error) = 0;
};

// Called from any thread, several at once.
class PhBoxTrackingProvider {
public:
  virtual ~PhBoxTrackingProvider() = default;

  virtual std::string name() const = 0;
  virtual std::vector<PhBoxMethod> methods() const = 0;
  // A step of one of its ways with its model files (as many as the way's
  // `models`). Null with the reason when it cannot be made.
  virtual std::unique_ptr<PhBoxTrackerStep>
  createStep(const std::string &method,
             const std::vector<std::string> &modelFiles,
             std::string &error) = 0;
};
