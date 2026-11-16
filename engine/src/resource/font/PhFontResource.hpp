#pragma once

#include "font/PhFontFace.hpp"
#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"

#include <string>

// A font as an asset: the face (PhFontFace) a subclass names --
// PhFileFontResource a project file, PhSystemFontResource an OS-installed face
// resolved through PhFontSystem.
class PH_API PhFontResource : public PhResource {
public:
  bool needsMainThreadFinalize() const override { return false; }

  const PhFontFace &face() const { return _face; }
  bool isFaceReady() const { return _face.isReady(); }

protected:
  void onLoad() override;
  void onUnload() override;

  // Path (engine-virtual or absolute) of the face to load; empty = no face.
  virtual std::string faceFile() const = 0;
  // Drop the current face and re-resolve via faceFile(); for subclasses whose
  // face selection changed (e.g. a system font's family).
  void reloadFace();

private:
  PhFontFace _face;
};
