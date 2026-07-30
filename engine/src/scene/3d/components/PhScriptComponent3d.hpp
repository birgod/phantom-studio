#pragma once

#include "PhApi.hpp"
#include "PhComponent3d.hpp"
#include "PhScriptHost.hpp"

// Carries a script class on a 3D node. The component the user sees is their own
// class: this object reports the script's type, so the property panel, the
// scene file and the AI tools all show `Spinner`, not `PhScriptComponent3d`.
//
// Everything about holding the source lives in PhScriptHost; what is here is
// the 3D lifecycle and the reflected surface. The engine base is listed first
// on purpose -- see PhScriptHost.
class PH_API PhScriptComponent3d : public PhComponent3d, public PhScriptHost {
public:
  PhScriptComponent3d() = default;
  ~PhScriptComponent3d() override = default;

  PhScriptComponent3d(const PhScriptComponent3d &) = delete;
  PhScriptComponent3d &operator=(const PhScriptComponent3d &) = delete;

  PhTypeInfo *getTypeInfo() const override;

  // Rebuild the instance from the current source. Exposed so the editor can
  // retry after fixing a script without reloading the scene.
  bool reloadScript();

protected:
  void onLoad() override;
  void onUnload() override;
  void onStart() override;
  void onStop() override;
  void onUpdate(double deltaTime) override;

  PhObject *scriptOwner() override { return this; }
};
