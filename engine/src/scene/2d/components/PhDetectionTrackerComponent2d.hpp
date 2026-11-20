#pragma once

#include "cv/PhDetectionTracking.hpp"
#include "reflection/PhApi.hpp"
#include "scene/2d/PhComponent2d.hpp"

#include <memory>
#include <string>
#include <vector>

class PhObjectDetectorComponent2d;

/**
 * @brief Keeps an id on each thing the detector on its node finds
 *
 * Each picture the Object Detector on this node looks at is one step of a
 * tracker (PhDetectionTracker: ByteTrack, OC-SORT or BoT-SORT), as long after
 * the last as the pictures were taken. The tracks are in the picture's pixels,
 * as the detections are; the detector's pixelToWorld puts them in the world,
 * and the editor draws them over the scene -- solid while found, only their
 * corners while expected.
 *
 * A Counting Line under this node (or on it) counts what crosses it.
 */
class PH_API PhDetectionTrackerComponent2d : public PhComponent2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhDetectionTrackerComponent2d();
  ~PhDetectionTrackerComponent2d() override;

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
  void setInertia(float inertia);
  // Seconds each picture stands for; 0 takes them from when the pictures
  // were taken.
  float getFixedStep() const;
  void setFixedStep(float seconds);
  bool getShowTracks() const;
  void setShowTracks(bool show);
  // Each track's id and class under its box ("#3 car").
  bool getShowLabels() const;
  void setShowLabels(bool show);

  // The tracks after the last step, ordered by id, in the picture's pixels.
  const std::vector<PhTrackedDetection> &tracks() const;
  // Steps taken: one for each picture the detector looked at.
  int getSteps() const;
  int getCount() const;
  // "#3 car, #5 motorcycle": the tracks, for a panel.
  std::string getSummary() const;
  void reset();

  // The detector on this node, whose pictures these are.
  PhObjectDetectorComponent2d *detector() const;

  void onUpdateContent() override;
  void onStart() override;
  void onUnload() override;
  void drawGizmo(const PhGizmo2dContext &context) override;
};
