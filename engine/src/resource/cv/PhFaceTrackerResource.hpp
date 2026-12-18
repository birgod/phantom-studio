#pragma once

#include "core/PhRef.hpp"
#include "cv/PhFaceAnalysis.hpp"
#include "cv/PhFaceProvider.hpp"
#include "cv/PhFaceTracking.hpp"
#include "reflection/PhApi.hpp"
#include "resource/device/PhProcessorResource.hpp"

#include <memory>
#include <string>
#include <vector>

// Faces seen by a camera, as a device: the ways of finding them that plugins
// bring (phFaceMethods) run on the camera's picture, and what is found comes
// out as sensors --
//   Faces        every face: where, its points, its id, who it is
//   Expressions  the largest face's ARKit blend shapes (from 68 points), for an
//                Expressions component on a figure
//   Head         where the largest face's head is and how it is turned, in the
//                camera's space, for a Tracked Pose
//   Annotated    the picture with the faces drawn on it
//
// It knows people by being shown them: Enroll takes the largest face in view
// as the person named, a few times over for a few looks, and the faces are
// told apart by the recogniser from then on. The looks are kept in the asset.
//
// It runs on its own thread, always on the newest picture.
class PH_API PhFaceTrackerResource : public PhProcessorResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhFaceTrackerResource();
  ~PhFaceTrackerResource() override;

  PhRef<PhSensorSourceResource> camera() const;
  void setCamera(PhRef<PhSensorSourceResource> camera);
  // The camera's picture; empty, its first.
  const std::string &sensor() const;
  void setSensor(const std::string &name);
  std::string sensorOptions() const;

  // The ways (phFaceMethods names) and their models.
  const std::string &detector() const;
  void setDetector(const std::string &method);
  PhRef<PhResource> detectorModel() const;
  void setDetectorModel(PhRef<PhResource> model);
  const std::string &landmarks() const;
  void setLandmarks(const std::string &method);
  PhRef<PhResource> landmarkModel() const;
  void setLandmarkModel(PhRef<PhResource> model);
  const std::string &recogniser() const;
  void setRecogniser(const std::string &method);
  PhRef<PhResource> recogniserModel() const;
  void setRecogniserModel(PhRef<PhResource> model);

  float minScore() const;
  void setMinScore(float score);
  int maxFaces() const;
  void setMaxFaces(int faces);
  int smallestFace() const;
  void setSmallestFace(int pixels);
  // How far apart two faces may be and still be one person, in the
  // recogniser's measure; 0 is its own (dlib ResNet 0.6, OpenCV SFace 0.637).
  float matchDistance() const;
  void setMatchDistance(float distance);
  float smoothing() const;
  void setSmoothing(float smoothing);
  // Left for right, as in a mirror: the performer's right eye shuts the
  // figure's left, and the head turns the way a reflection does.
  bool mirror() const;
  void setMirror(bool mirror);

  // ── People ─────────────────────────────────────────────────────────────
  const std::vector<PhFacePerson> &people() const;
  void setPeople(const std::vector<PhFacePerson> &people);
  // The name Enroll and Forget act on.
  const std::string &personName() const;
  void setPersonName(const std::string &name);
  // Takes the largest face in view as `personName` (another look at them when
  // they are known already). Says in the status how it went.
  void enroll();
  // The same for a name given, waiting for it: true when it was taken.
  bool enrollAs(const std::string &name);
  void forget();
  // Who it knows, with how many looks at each.
  std::string known() const;

  // ── The face at rest ───────────────────────────────────────────────────
  const PhFaceMeasures &neutral() const;
  void setNeutral(const PhFaceMeasures &neutral);
  // The largest face as it is now is the face at rest: its expressions read
  // from there.
  void setNeutralFace();
  void resetNeutralFace();

  // Pictures looked at per second.
  float rate() const;
  // Pictures looked at so far: for whoever waits for one.
  uint64_t picturesSeen() const;

  // PhMeta::OptionsMethod answers for the properties above.
  std::string detectorOptions() const;
  std::string detectorModelOptions() const;
  std::string landmarkOptions() const;
  std::string landmarkModelOptions() const;
  std::string recogniserOptions() const;
  std::string recogniserModelOptions() const;

  // ── For whatever else names the ways (the Detect Faces node) ───────────
  // The choices of a way: PhMeta::OptionsMethod lines, the empty one first when
  // `optional` ("None"), else "Default".
  static std::string methodOptions(PhFaceStage stage, bool optional);
  // The model assets a way takes, as PhMeta::OptionsMethod lines.
  static std::string modelOptions(const std::string &method);
  // A model asset's file: what a provider is given.
  static std::string modelFile(const PhResource *model);

protected:
  void onEnable() override;
  void onDisable() override;
};
