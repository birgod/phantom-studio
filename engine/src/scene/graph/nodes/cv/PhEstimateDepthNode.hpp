#pragma once

#include "core/PhRef.hpp"
#include "cv/PhMonoDepth.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhAsyncGraphNode.hpp"

#include <memory>

class PhModelResource;

// Depth from one picture (PhMonoDepth.hpp): `depth` is R32F metres -- a
// Metres model's as it is, a Relative one's spread from Near to Far --
// `image` it coloured, near warm and far cool. For a camera, the Monocular
// Depth asset does the same on a thread of its own.
class PH_API PhEstimateDepthNode : public PhAsyncGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhEstimateDepthNode();
  ~PhEstimateDepthNode() override;

  PhRef<PhModelResource> getModel() const;
  void setModel(PhRef<PhModelResource> model);
  PhMonoDepthValues getValues() const;
  void setValues(PhMonoDepthValues values);
  int getInputSize() const;
  void setInputSize(int size);
  float getNear() const;
  void setNear(float metres);
  float getFar() const;
  void setFar(float metres);
  // Metres: the training lens's degrees across, for a picture taken through
  // `fieldOfView` degrees across (phDepthForLens); 0 leaves it.
  float getTrainedFieldOfView() const;
  void setTrainedFieldOfView(float degrees);
  float getFieldOfView() const;
  void setFieldOfView(float degrees);

  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onAsyncReset() override;
};
