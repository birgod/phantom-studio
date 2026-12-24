#pragma once

#include "core/PhRef.hpp"
#include "graph/nodes/channels/PhMergeChannelsNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

class PhGraphValuesResource;

// Numbers of this graph as a sensor of a Graph Values asset, one sample a step:
// put together and named as Merge Channels does, which is what comes out.
class PH_API PhPublishValuesNode : public PhMergeChannelsNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPublishValuesNode();
  ~PhPublishValuesNode() override;

  PhRef<PhGraphValuesResource> device() const;
  void setDevice(PhRef<PhGraphValuesResource> device);

  void process() override;

protected:
  void onStop() override;
};
