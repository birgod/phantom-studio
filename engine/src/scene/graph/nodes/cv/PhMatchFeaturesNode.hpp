#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhAsyncGraphNode.hpp"

#include <memory>

// Places two pictures both show, found by how they look (the calibration
// plugin's: SIFT, each match kept only when it is clearly better than the
// next). `matches` is a tensor with a row for each: x, y in the first picture,
// x, y in the second, in pixels. Some are wrong; a Fundamental Matrix sorts
// them. `image` shows the two side by side with the matches joined.
class PH_API PhMatchFeaturesNode : public PhAsyncGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMatchFeaturesNode();
  ~PhMatchFeaturesNode() override;

  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onAsyncReset() override;
};
