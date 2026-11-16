#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhAsyncGraphNode.hpp"

#include <memory>

class PhSensorSourceResource;

// Fire a still camera's shutter, or focus it. A picture takes as long as its
// exposure, so this runs off the graph thread. The camera's live view is its
// own sensor, read with a Camera Sensor node.
class PH_API PhStillCaptureNode : public PhAsyncGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhStillCaptureNode();
  ~PhStillCaptureNode() override;

  // Any device asset that offers a still camera.
  PhRef<PhSensorSourceResource> device() const;
  void setDevice(PhRef<PhSensorSourceResource> device);

  bool needsGraphTick() const override;

  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;

protected:
  void onLoad() override;
  void onUnload() override;
};
