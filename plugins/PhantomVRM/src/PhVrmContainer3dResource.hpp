#pragma once

#include <resource/3d/PhSceneContainer3dResource.hpp>
#include "PhVrmModel.hpp"

#include <memory>
#include <mutex>
#include <string>

// A VRM avatar as an asset: its glTF's meshes, materials, skins and nodes like
// any model's, and what VRM adds (PhVrmModel). A model built from it carries
// its humanoid (PhHumanoidComponent3d, every bone the file names and no
// guessed one), a PhVrmComponent3d that points back here, its face
// (PhVrmExpressionsComponent3d, PhVrmLookAtComponent3d), its spring bones
// (PhVrmSpringBoneComponent3d), and MToon materials with their outlines.
class PhVrmContainer3dResource : public PhSceneContainer3dResource {
public:
  // What VRM adds, read from the file the contents came from (once per read of
  // it); null when that is no VRM.
  std::shared_ptr<const PhVrmModel> vrm() const;
  // Where the glTF node of that index stands in a model built from here
  // (getNodePath); empty for none.
  std::string getNodePathOf(int source) const;

  void finishInstance(PhNode3d &root) const override;
  bool isFoldable() const override { return false; }

protected:
  Ph3dCodecInterface *codecFor(const std::string &path) const override;
  // MToon for each material the VRM draws so, and its outline beside it
  // ("materials/<i>/outline").
  std::shared_ptr<PhMaterial3dResource>
  createMaterial(size_t index, const std::string &id,
                 const Ph3dDecodeMaterial &decoded,
                 const TextureOf &textureOf) override;
  void onReload() override;

private:
  mutable std::mutex _mutex;
  mutable std::string _modelPath;
  mutable std::shared_ptr<const PhVrmModel> _model;
};
