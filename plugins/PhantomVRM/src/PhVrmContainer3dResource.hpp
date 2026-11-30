#pragma once

#include <resource/3d/PhSceneContainer3dResource.hpp>
#include "PhVrmModel.hpp"

#include <memory>
#include <mutex>
#include <string>

// A VRM avatar as an asset: its glTF's meshes, materials, skins and nodes like
// any model's, and what VRM adds (PhVrmModel). A model built from it carries
// its humanoid (PhHumanoidComponent3d, every bone the file names and no
// guessed one) and a PhVrmComponent3d that points back here.
class PhVrmContainer3dResource : public PhSceneContainer3dResource {
public:
  // What VRM adds, read from the file the contents came from (once per file);
  // null when that is no VRM.
  std::shared_ptr<const PhVrmModel> getVrm() const;

  void finishInstance(PhNode3d &root) const override;

protected:
  Ph3dCodecInterface *codecFor(const std::string &path) const override;

private:
  mutable std::mutex _mutex;
  mutable std::string _modelPath;
  mutable std::shared_ptr<const PhVrmModel> _model;
};
