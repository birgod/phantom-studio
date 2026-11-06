#pragma once

#include "PhPclAsyncNode.hpp"
#include "PhPclSegmentation.hpp"

// The object around a seed point cut from the rest of a cloud (PCL's min-cut):
// along where its points are furthest from their neighbours. `object` and
// `rest` out are the two parts, `pointCloud` both with the object in colour.
// The seed is a property -- drive it from a pin to point at what to cut.
class PhPclMinCutNode : public PhPclAsyncNode {
public:
  PhPclMinCutNode();
  ~PhPclMinCutNode() override;

  PhPcl::MinCutSettings settings;

protected:
  bool snapshot(const std::shared_ptr<const PhPointCloud> &cloud) override;
  void compute() override;
  void adopt() override;
  void publish() override;
  void clear() override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
