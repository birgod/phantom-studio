#pragma once

#include "PhApi.hpp"
#include "PhGraphNode.hpp"
#include "PhResource.hpp"
#include "PhResourceClaim.hpp"
#include "PhUndistort.hpp"
#include <memory>
#include <string>

// A camera's picture with its lens taken out, so what is straight in the world
// is straight in the picture. The lens is a Lens Calibrator's answer, or a Lens
// read at its rings. Nothing comes out without one: a picture that passed
// through unchanged would look right and be wrong.
class PH_API PhUndistortNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhUndistortNode();
  ~PhUndistortNode() override;

  PhSharedRef<PhResource> getLens() const;
  void setLens(PhSharedRef<PhResource> lens);
  float getZoom() const;
  void setZoom(float zoom);
  float getFocus() const;
  void setFocus(float focus);
  PhUndistortFit getFit() const;
  void setFit(PhUndistortFit fit);

  // The assets that can be chosen, one "id<TAB>name" a line.
  std::string lensChoices() const;
  // Whether the lens chosen has rings to read it at.
  bool readsRings() const;

  void process() override;
};
