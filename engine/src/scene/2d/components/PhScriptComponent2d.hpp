#pragma once

#include "PhApi.hpp"
#include "PhComponent2d.hpp"
#include "PhScriptHost.hpp"

// Carries a script class on a 2D node. The component the user sees is their own
// class: this object reports the script's type, so the property panel, the
// scene file and the AI tools all show `Spinner`, not `PhScriptComponent2d`.
//
// Everything about holding the source lives in PhScriptHost; what is here is
// the 2D lifecycle and the reflected surface. The engine base is listed first
// on purpose -- see PhScriptHost.
class PH_API PhScriptComponent2d : public PhComponent2d, public PhScriptHost {
public:
  PhScriptComponent2d() = default;
  ~PhScriptComponent2d() override = default;

  PhScriptComponent2d(const PhScriptComponent2d &) = delete;
  PhScriptComponent2d &operator=(const PhScriptComponent2d &) = delete;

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
