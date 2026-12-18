#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "resource/device/PhSensorSourceResource.hpp"
#include "resource/procedure/PhProcedureResource.hpp"

#include <memory>
#include <string>

// Measures how late a tracker's readings are against a camera's picture: what a
// Tracked Pose's and a Tracked Lens's delay should be. Pan and tilt the camera,
// and work the zoom, unevenly, in front of anything with detail in it, for the
// few seconds it listens; nothing has to be set up in the scene, and it needs
// no marks.
//
// Nothing changes until a Tracked Pose or Tracked Lens that names this takes
// the answer (Apply Measured Delay, on its card).
class PH_API PhTrackingDelayResource : public PhProcedureResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhTrackingDelayResource();
  ~PhTrackingDelayResource() override;

  std::vector<PhProcedureStep> steps() const override;

  // The camera's picture: a device or a media input, as a plate is.
  PhRef<PhResource> picture() const;
  void setPicture(PhRef<PhResource> picture);
  const std::string &pictureSensor() const;
  void setPictureSensor(const std::string &name);
  std::string pictureOptions() const;
  std::string pictureSensorOptions() const;

  PhRef<PhSensorSourceResource> tracker() const;
  void setTracker(PhRef<PhSensorSourceResource> tracker);
  const std::string &poseSensor() const;
  void setPoseSensor(const std::string &name);
  std::string poseSensorOptions() const;
  const std::string &lensSensor() const;
  void setLensSensor(const std::string &name);
  std::string lensSensorOptions() const;

  // How long it listens.
  float seconds() const;
  void setSeconds(float seconds);
  // The longest delay it looks for, either way round the shortest.
  float longestDelay() const;
  void setLongestDelay(float seconds);

  // Listening, on a thread of its own: Measure returns at once.
  bool measure();
  void cancel();
  bool isMeasuring() const;
  // The same, returning with the answer. For a script or a tool.
  bool measureAndWait();

  bool hasPoseDelay() const;
  double poseDelay() const; // seconds; negative when the picture came first
  double poseMatch() const; // how well the two agreed there, 0 to 1
  bool hasLensDelay() const;
  double lensDelay() const;
  double lensMatch() const;
};
