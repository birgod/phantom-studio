#pragma once

#include "core/PhDiagnostic.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/3d/PhHumanoid3d.hpp"

#include <map>
#include <memory>
#include <string>

// Says which node of the figure under this one is which humanoid bone, for
// what retargets to it or from it (PhRetargetComponent3d) -- needed only where
// the guess from the names is wrong. Every bone not named here is guessed
// (phGuessHumanoidBones), so a Mixamo, VRoid or BVH figure needs nothing.
class PH_API PhHumanoidComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhHumanoidComponent3d();
  ~PhHumanoidComponent3d() override;

  PhHumanoidComponent3d(const PhHumanoidComponent3d &) = delete;
  PhHumanoidComponent3d &operator=(const PhHumanoidComponent3d &) = delete;

  // VRM's bone name ("leftUpperArm") -> the node's name, or a path from this
  // node. An empty name leaves the bone out.
  const std::map<std::string, std::string> &getBones() const;
  void setBones(const std::map<std::string, std::string> &bones);

  // Which node is which bone, overrides and guesses together, and the rest it
  // stood in when recognised (PhHumanoidFigure3d). On the scene's thread.
  const PhHumanoidFigure3d &figure();
  // Takes the figure up again: its rest becomes where it stands now.
  void retakeRest();

  // Bone -> node name, as resolved; what the property panel shows.
  std::map<std::string, std::string> getMapping() const;
  PhDiagnostic getStatus() const;

  // Resolves each step, so the mapping shown is current.
  void onUpdateContent() override;
};
