#pragma once

#include "PhApi.hpp"
#include "PhGraphNode.hpp"
#include "PhRef.hpp"
#include <memory>

class PhWebCamTexture;

// Source node: taps the latest captured frame of a referenced webcam texture as
// a CPU image. Activates the camera while the graph is live, like a component
// claiming the resource.
class PH_API PhWebCamImageNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhWebCamImageNode();
  ~PhWebCamImageNode() override;

  PhSharedRef<PhWebCamTexture> camera() const;
  void setCamera(PhSharedRef<PhWebCamTexture> camera);

  void process() override;

protected:
  void onLoad() override;
  void onUnload() override;
};
