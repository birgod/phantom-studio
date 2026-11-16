#pragma once

#include "PhPclAsyncNode.hpp"
#include "PhPclRegistration.hpp"

#include <memory>

// Where a shape is in the cloud coming in, by ICP (PhPcl::align): a part on a
// table, a robot in a room, a scan in a map. `reference` is the shape; the
// first run starts from `position` / `rotation` (YXZ degrees, as a node's), and
// with `followOn` every next one from where the last ended, which follows the
// shape as it moves. `reset` starts from the guess again.
//
// Out: `transform`, a 4 x 4 tensor taking the shape's points into the cloud's
// frame; `position` and `rotation` (YXZ degrees) of the same; `pointCloud`,
// the shape where it was found; `error`, metres root mean square between the
// matched points; `converged`.
class PhPclAlignNode : public PhPclAsyncNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPcl::AlignSettings settings;
  bool followOn = true;

  PhPclAlignNode();
  ~PhPclAlignNode() override;

protected:
  bool wantsRun() override;
  bool snapshot(const std::shared_ptr<const PhPointCloud> &cloud) override;
  void compute() override;
  void adopt() override;
  void publish() override;
  void clear() override;
};
