#pragma once

#include "PhApi.hpp"
#include "PhComponent3d.hpp"
#include "PhScriptHost.hpp"
#include "PhScriptResource.hpp"
#include <memory>
#include <string>

// Carries a script class on a 3D node. The component the user sees is their own
// class: this object reports the script's type, so the property panel, the
// scene file and the AI tools all show `Spinner`, not `PhScriptComponent3d`.
//
// The engine base is listed first on purpose -- see PhScriptHost.
class PH_API PhScriptComponent3d : public PhComponent3d, public PhScriptHost {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhScriptComponent3d();
  ~PhScriptComponent3d() override;

  PhScriptComponent3d(const PhScriptComponent3d &) = delete;
  PhScriptComponent3d &operator=(const PhScriptComponent3d &) = delete;

  PhTypeInfo *getTypeInfo() const override;

  PhSharedRef<PhScriptResource> scriptAsset() const;
  void setScriptAsset(PhSharedRef<PhScriptResource> asset);

  PhScriptSourceMode scriptMode() const;
  void setScriptMode(PhScriptSourceMode mode);

  const std::string &scriptCode() const;
  void setScriptCode(const std::string &code);

  const std::string &scriptLanguage() const;
  void setScriptLanguage(const std::string &language);

  const std::string &scriptClass() const;
  void setScriptClass(const std::string &className);

  // Rebuild the instance from the current source. Exposed so the editor can
  // retry after fixing a script without reloading the scene.
  bool reloadScript();

protected:
  void onLoad() override;
  void onUnload() override;
  void onStart() override;
  void onUpdate(double deltaTime) override;

  PhObject *scriptOwner() override { return this; }

private:
  void syncSource();
};
