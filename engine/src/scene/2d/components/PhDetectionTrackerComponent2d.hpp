#pragma once

#include "cv/PhDetectionTracking.hpp"
#include "reflection/PhApi.hpp"
#include "scene/2d/PhComponent2d.hpp"

#include <memory>
#include <string>
#include <vector>

class PhImage;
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

  PhDetectionTrackerMethod method() const;
  void setMethod(PhDetectionTrackerMethod method);
  float highScore() const;
  void setHighScore(float score);
  float lowScore() const;
  void setLowScore(float score);
  float newTrackScore() const;
  void setNewTrackScore(float score);
  float matchOverlap() const;
  void setMatchOverlap(float overlap);
  float lowMatchOverlap() const;
  void setLowMatchOverlap(float overlap);
  int confirmHits() const;
  void setConfirmHits(int hits);
  float lostTime() const;
  void setLostTime(float seconds);
  float frameRate() const;
  void setFrameRate(float rate);
  float inertia() const;
  void setInertia(float inertia);
  // Seconds each picture stands for; 0 takes them from when the pictures
  // were taken.
  float fixedStep() const;
  void setFixedStep(float seconds);
  bool showTracks() const;
  void setShowTracks(bool show);
  // Each track's id and class under its box ("#3 car").
  bool showLabels() const;
  void setShowLabels(bool show);

  // Whether to paint `picture`.
  bool drawPicture() const;
  void setDrawPicture(bool draw);
  // The picture the detector last looked at, with what is followed and the
  // Counting Lines under this node painted on it: boxes and their "#3 car",
  // each line with its margin, its arrow and its counts, the part looked at
  // again. Made once a step, while Draw Picture is on; null otherwise. What a
  // stream (MJPEG Server) shows of the gate.
  std::shared_ptr<PhImage> picture() const;

  // The tracks after the last step, ordered by id, in the picture's pixels.
  const std::vector<PhTrackedDetection> &tracks() const;
  // Steps taken: one for each picture the detector looked at.
  int steps() const;
  int count() const;
  // "#3 car, #5 motorcycle": the tracks, for a panel.
  std::string summary() const;
  void reset();

  // The detector on this node, whose pictures these are.
  PhObjectDetectorComponent2d *detector() const;

  void onUpdateContent() override;
  void onStart() override;
  void onUnload() override;
  void drawGizmo(const PhGizmo2dContext &context) override;
};
