#pragma once

#include "core/PhRef.hpp"
#include "graph/PhAsyncGraphNode.hpp"
#include "reflection/PhApi.hpp"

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

  std::string detectorOptions() const;
  std::string detectorModelOptions() const;
  std::string landmarkOptions() const;
  std::string landmarkModelOptions() const;
  std::string recogniserOptions() const;
  std::string recogniserModelOptions() const;

  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onAsyncReset() override;
};
