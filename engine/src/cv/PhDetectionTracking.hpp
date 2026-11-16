#pragma once

#include "cv/PhObjectDetection.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

// Many things found picture after picture by a detector (PhObjectDetection),
// each kept under one id: tracking by detection, the way the current
// multi-object trackers do it. Boxes are in the picture's pixels.
//
// ByteTrack (Zhang et al., ECCV 2022): a Kalman filter on the box's centre,
// aspect and height; the sure detections are matched by overlap first, then
// the unsure ones are given to what is still unmatched -- a car half hidden
// or far off goes on being followed through the frames its score drops.
//
// OC-SORT (Cao et al., CVPR 2023): SORT's filter on centre, area and aspect,
// with what the observations say put first. Matching weighs how well the way
// to a detection agrees with the way the thing was going (momentum); one lost
// for a while is matched again against where it was last seen (recovery); and
// when it is found again, the filter is run back over a straight path from
// where it was lost to where it is (re-update), so the time it was missing
// does not leave it with a wrong speed.
//
// BoT-SORT (Aharon et al., 2022): ByteTrack's matching with a filter on the
// centre, width and height, and, when each detection comes with an appearance
// feature (a re-identification model's embedding), what something looks like
// as well as where it is. The camera's own motion is not compensated: it is
// for cameras standing still.
//
// Each track keeps a tally of the classes it was found as, weighted by score:
// its label is the one most found, so one picture that takes a van for a truck
// does not make it a truck.

enum class PhDetectionTrackerMethod : uint8_t { ByteTrack, OcSort, BotSort };

struct PhDetectionTrackerOptions {
  PhDetectionTrackerMethod method = PhDetectionTrackerMethod::ByteTrack;
  // Detections at least this sure are matched first and may start a track;
  // those from lowScore up to it only carry on one already followed.
  float highScore = 0.5f;
  float lowScore = 0.1f;
  // A detection left over at least this sure starts a track.
  float newTrackScore = 0.6f;
  // The least overlap (intersection over union) a match may have: with the
  // sure ones -- times the detection's score, when fuseScore -- with the
  // unsure ones, and with a track not yet confirmed.
  float matchOverlap = 0.2f;
  float lowMatchOverlap = 0.5f;
  float unconfirmedOverlap = 0.3f;
  bool fuseScore = true;
  bool useLowScores = true;
  // Detections in a row before a track counts (and gets its id); one not yet
  // counted that is missed once is dropped. The first picture's count at once.
  int confirmHits = 2;
  // Seconds a counted track goes on being predicted with nothing found of it.
  float lostTime = 1.0f;
  // The pictures a second the motion model's noise is set for: its steps are
  // seconds times this, so a stream that skips frames is still followed.
  float frameRate = 30.0f;

  // OC-SORT: how much the agreement of directions weighs against overlap, and
  // how many steps back the direction is taken from.
  float inertia = 0.2f;
  int momentumSteps = 3;

  // BoT-SORT with features: farther than this (cosine distance, halved) does
  // not look the same; nor does anything overlapping less than proximity.
  float appearanceDistance = 0.25f;
  float proximityOverlap = 0.5f;
  // How much of a track's feature is kept from before at each match.
  float featureMomentum = 0.9f;
};

struct PhTrackedDetection {
  int id = 0;
  // Where it is now (pixels, top-left corner and size): what was found of it
  // in this picture as the method has it, or where it is expected when not
  // found.
  float x = 0.0f, y = 0.0f, width = 0.0f, height = 0.0f;
  // The score of the detection it was last given.
  float score = 0.0f;
  // The class it was most found as, and what share of its tally that is.
  int label = 0;
  float labelShare = 0.0f;
  // The class of the detection it was given in this picture; -1 for none.
  int foundAs = -1;
  // Of the box's centre, pixels a second.
  PhVector2f velocity = PhVector2f(0.0f, 0.0f);
  // Whether a detection was given to it in this picture, and which (its index
  // in what update() was given; -1 for none).
  bool seen = false;
  int detection = -1;
  // Detections it has been given, and seconds since it started.
  int hits = 0;
  float age = 0.0f;
};

/**
 * @brief Keeps an id on each thing a detector finds, picture after picture
 *
 * Not thread safe: one stream, one thread.
 */
class PH_API PhDetectionTracker {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  explicit PhDetectionTracker(
      const PhDetectionTrackerOptions &options = PhDetectionTrackerOptions());
  ~PhDetectionTracker();

  PhDetectionTracker(const PhDetectionTracker &) = delete;
  PhDetectionTracker &operator=(const PhDetectionTracker &) = delete;

  const PhDetectionTrackerOptions &options() const;
  // Takes effect from the next update. Another method starts over.
  void setOptions(const PhDetectionTrackerOptions &options);

  // What was found in this picture, `dt` seconds after the last one (0 or
  // less: one frame at frameRate). `features`, when not empty, has an
  // appearance feature for each detection (any length, the same for all;
  // empty for one without), which BoT-SORT matches by. Returns the counted
  // tracks, seen or not, ordered by id.
  const std::vector<PhTrackedDetection> &
  update(std::span<const PhDetection> detections, float dt,
         std::span<const std::vector<float>> features = {});
  const std::vector<PhTrackedDetection> &tracks() const;
  void reset();
};
