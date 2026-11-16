#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhAsyncGraphNode.hpp"

#include <memory>

class PhModelResource;

// The people in a picture, by the person detector the Body Tracker uses
// (YOLOX as mmdeploy exports it, PhPoseEstimation.hpp). `people` is a tensor
// with a row for each, the most certain first: x, y, width, height, score --
// the box Track Box starts from. `mask` is the picture's size, white within
// their boxes (where Detect Corners looks); `image` shows them.
class PH_API PhDetectPeopleNode : public PhAsyncGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhDetectPeopleNode();
  ~PhDetectPeopleNode() override;

  PhRef<PhModelResource> getModel() const;
  void setModel(PhRef<PhModelResource> model);
  float getThreshold() const;
  void setThreshold(float score);
  int getMaxPeople() const;
  void setMaxPeople(int count);

  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onAsyncReset() override;
};
