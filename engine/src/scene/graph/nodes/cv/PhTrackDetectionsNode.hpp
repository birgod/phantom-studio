#pragma once

#include "cv/PhDetectionTracking.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

// Keeps an id on each thing Detect Objects finds (PhDetectionTracking.hpp):
// ByteTrack, OC-SORT or BoT-SORT. One step for each `step` pulse -- wire
// Detect Objects' `done` to it -- so a picture with nothing found still moves
// the tracks on.
//
// In: `detections`, rows of x, y, width, height and, when there, score and
// label (Detect Objects' rows); `features`, a row of appearance for each
// detection, for BoT-SORT; `image`, to draw the tracks on.
//
// Out: `tracks`, a row for each counted track by id: id, x, y, width, height,
// score, label (the class it was most found as), that label's share of its
// tally, velocity x and y (pixels a second), whether it was seen in this
// picture, how many detections it has been given, and the class of the one
// it was given in this picture (-1 for none); `appeared` /
// `disappeared` with the id in `id`, once for each; `image` with the tracks.
class PH_API PhTrackDetectionsNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTrackDetectionsNode();
  ~PhTrackDetectionsNode() override;

  PhDetectionTrackerMethod getMethod() const;
  void setMethod(PhDetectionTrackerMethod method);
  float getHighScore() const;
  void setHighScore(float score);
  float getLowScore() const;
  void setLowScore(float score);
  float getNewTrackScore() const;
  void setNewTrackScore(float score);
  float getMatchOverlap() const;
  void setMatchOverlap(float overlap);
  float getLowMatchOverlap() const;
  void setLowMatchOverlap(float overlap);
  int getConfirmHits() const;
  void setConfirmHits(int hits);
  float getLostTime() const;
  void setLostTime(float seconds);
  float getFrameRate() const;
  void setFrameRate(float rate);
  float getInertia() const;
  void setInertia(float weight);
  float getAppearanceDistance() const;
  void setAppearanceDistance(float distance);
  // Seconds a step stands for; 0 takes the time between steps from the clock.
  // A video read faster or slower than it plays wants its frame time here.
  float getFixedStep() const;
  void setFixedStep(float seconds);

  const PhDetectionTracker &tracker() const;

  void process() override;

protected:
  void onStart() override;
};
