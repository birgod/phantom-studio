#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhAsyncGraphNode.hpp"

#include <memory>
#include <string>

class PhResource;

// The faces in a picture, with the ways a Face Tracker uses (phFaceMethods):
// `faces` is a tensor with one row for each, the largest first -- x, y, width,
// height (pixels), score, yaw, pitch, roll (degrees, through a webcam's lens)
// -- and the largest one's points and descriptor come out on their own. One
// picture at a time, no ids: following faces is the Face Tracker's.
class PH_API PhDetectFacesNode : public PhAsyncGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhDetectFacesNode();
  ~PhDetectFacesNode() override;

  const std::string &getDetector() const;
  void setDetector(const std::string &method);
  PhRef<PhResource> getDetectorModel() const;
  void setDetectorModel(PhRef<PhResource> model);
  const std::string &getLandmarks() const;
  void setLandmarks(const std::string &method);
  PhRef<PhResource> getLandmarkModel() const;
  void setLandmarkModel(PhRef<PhResource> model);
  const std::string &getRecogniser() const;
  void setRecogniser(const std::string &method);
  PhRef<PhResource> getRecogniserModel() const;
  void setRecogniserModel(PhRef<PhResource> model);
  float getMinScore() const;
  void setMinScore(float score);
  int getMaxFaces() const;
  void setMaxFaces(int faces);
  int getSmallestFace() const;
  void setSmallestFace(int pixels);

  std::string detectorChoices() const;
  std::string detectorModelChoices() const;
  std::string landmarkChoices() const;
  std::string landmarkModelChoices() const;
  std::string recogniserChoices() const;
  std::string recogniserModelChoices() const;

  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onAsyncReset() override;
};
