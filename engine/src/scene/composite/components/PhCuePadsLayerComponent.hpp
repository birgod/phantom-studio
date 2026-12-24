#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/composite/components/PhControlLayerComponent.hpp"

#include <memory>

class PhCueGridResource;

/// A Cue Grid to press, on a panel or in a browser: a cell starts by itself, a
/// row by its name at the left, and a track stops by its name at the top. What
/// waits for its line blinks, and what plays shows how far it is.
class PH_API PhCuePadsLayerComponent : public PhControlLayerComponent {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCuePadsLayerComponent();
  ~PhCuePadsLayerComponent() override;

  PhRef<PhCueGridResource> grid() const;
  void setGrid(PhRef<PhCueGridResource> grid);

  bool takesPointer() const override { return true; }
  PhVector2f preferredLayerSize() const override { return {480.0f, 320.0f}; }
  void onUpdateContent() override;

protected:
  void pointed(const PhLayerPointer &pointer) override;
  void paint(PhPanelPainter &painter, const PhVector2f &size) const override;
};
