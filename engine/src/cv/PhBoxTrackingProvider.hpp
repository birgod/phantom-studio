#pragma once

#include "core/PhProvider.hpp"
#include "math/PhRect.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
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
class PhBoxTrackingProvider : public PhProvider {
public:
  static constexpr std::string_view kKind = "boxTracking";
  virtual ~PhBoxTrackingProvider() = default;

  virtual std::vector<PhBoxMethod> methods() const = 0;
  std::vector<std::string> offeredNames() const override {
    std::vector<std::string> names;
    for (const auto &method : methods())
      names.push_back(method.name);
    return names;
  }
  // A step of one of its ways with its model files (as many as the way's
  // `models`). Null with the reason when it cannot be made.
  virtual std::unique_ptr<PhBoxTrackerStep>
  createStep(const std::string &method,
             const std::vector<std::string> &modelFiles,
             std::string &error) = 0;
};

// The ways of following a box there are, from the providers registered
// (PhProviderServer). Safe from any thread.
PH_API std::vector<PhBoxMethod> phBoxMethods();
PH_API std::optional<PhBoxMethod> phFindBoxMethod(const std::string &name);
PH_API std::vector<std::string> phBoxMethodNames();
// The first way that needs no model; empty when there is none.
PH_API std::string phDefaultBoxMethod();
// A tracker of the way of this name, held as long as the caller likes: when
// the provider goes the tracker inside is destroyed and this answers that it
// is gone. Null with the reason when there is no such way or it cannot be
// made.
PH_API std::unique_ptr<PhBoxTrackerStep>
phCreateBoxTracker(const std::string &method,
                   const std::vector<std::string> &modelFiles,
                   std::string &error);
