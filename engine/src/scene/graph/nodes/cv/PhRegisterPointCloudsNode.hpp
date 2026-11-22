#pragma once

#include "cv/PhPointCloudRegistration.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhAsyncGraphNode.hpp"

#include <memory>
#include <string>

// Where `source` lies in `target` with nothing to start from
// (PhPointCloudRegistration.hpp): `transform`, a 4 x 4 tensor taking the
// source's points into the target's frame, `position` and `rotation` (YXZ
// degrees) of the same, `pointCloud` the source where it was found, `found`,
// `fitness` (the share of it that lands on the target) and `rmse` (metres).
// Runs again when either cloud or a setting changes. To follow something
// that moves, feed `transform` to Align Point Clouds (PhantomPCL) as its
// first guess.
class PH_API PhRegisterPointCloudsNode : public PhAsyncGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRegisterPointCloudsNode();
  ~PhRegisterPointCloudsNode() override;

  const std::string &getMethod() const;
  void setMethod(const std::string &method);
  std::string getMethodListStr() const;
  float getVoxel() const;
  void setVoxel(float metres);
  bool getRefine() const;
  void setRefine(bool refine);
  bool getUpright() const;
  void setUpright(bool upright);

  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onAsyncReset() override;
};
