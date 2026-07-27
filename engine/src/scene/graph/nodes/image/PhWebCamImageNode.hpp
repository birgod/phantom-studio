#pragma once

#include "PhApi.hpp"
#include "PhGraphNode.hpp"
#include "PhRef.hpp"
#include <memory>

class PhWebCamResource;

// Source node: taps the latest captured frame of a referenced webcam resource
// as a CPU image. Activates the device while the graph is live.
class PH_API PhWebCamImageNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhWebCamImageNode();
  ~PhWebCamImageNode() override;

  PhSharedRef<PhWebCamResource> webcam() const;
  void setWebcam(PhSharedRef<PhWebCamResource> webcam);

  void process() override;

protected:
  void onLoad() override;
  void onUnload() override;
};
