#pragma once

#include "core/PhSnapshot.hpp"
#include "font/PhFontFace.hpp"
#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"

#include <memory>
#include <string>

// A font as an asset: the face (PhFontFace) a subclass names --
// PhFileFontResource a project file, PhSystemFontResource an OS-installed face
// resolved through PhFontSystem.
class PH_API PhFontResource : public PhResource {
public:
  PhFontResource();

  // The face, never null (not ready until loaded). Choosing another face
  // replaces it whole; one taken here stays open, glyphs and all, for as long
  // as it is held -- a layout holds the one it was laid out with.
  std::shared_ptr<const PhFontFace> face() const { return _face.get(); }
  bool isFaceReady() const { return _face.get()->isReady(); }

protected:
  void onLoad() override;
  void onUnload() override;

  // Path (engine-virtual or absolute) of the face to load; empty = no face.
  virtual std::string faceFile() const = 0;
  // Which face of that file, where it has several.
  virtual int faceIndex() const { return 0; }
  // Open the face faceFile() names now, in place of the current one; for
  // subclasses whose face selection changed (e.g. a system font's family).
  void reloadFace();

private:
  PhSnapshot<PhFontFace> _face;
};
