#pragma once

#include "core/PhDiagnostic.hpp"
#include "scene/3d/PhPostEffect3d.hpp"

#include <memory>
#include <string>

// How the scene's light becomes the picture on a display, by a colour
// configuration (PhColorTransformProvider: OpenColorIO, with ACES in it), in
// place of the environment's tone mapping. Its exposure still applies.
//
// The view is baked into a table on a loading thread. Until the first one is
// there, and when none can be made, the environment's tone mapping draws; a
// change keeps the old table until the new one is ready.
class PH_API PhViewTransformComponent3d : public PhPostEffect3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhViewTransformComponent3d();
  ~PhViewTransformComponent3d() override;

  // Whose configuration, by the provider's name; empty is the default one.
  std::string provider() const;
  void setProvider(const std::string &name);
  // Empty: a display for what the scene draws in (PhScene::colorMode).
  std::string display() const;
  void setDisplay(const std::string &display);
  // Empty: the display's first view.
  std::string view() const;
  void setView(const std::string &view);
  // Empty: the view's own, which is mostly none.
  std::string look() const;
  void setLook(const std::string &look);

  // The choices there are for each, for a dropdown (PhMeta::OptionsMethod).
  std::string providerOptions() const;
  std::string displayOptions() const;
  std::string viewOptions() const;
  std::string lookOptions() const;

  PhDiagnostic status() const;

  void addTo(PhPostEffects &effects) const override;
  // While a table is being made, or made and not drawn with yet: a stopped
  // scene has to be drawn once more for it.
  bool hasLiveContent() const override;
  void onUpdateContent() override;
  void onUnload() override;
};
