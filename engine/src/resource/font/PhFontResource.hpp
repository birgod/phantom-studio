#pragma once

#include "core/PhSnapshot.hpp"
#include "font/PhFontFace.hpp"
#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"

#include <memory>
#include <string>

// What a text is set in: the font, and what the letters are of that it has not,
// as PhTextSettings has it.
struct PhFontChoice {
  std::shared_ptr<const PhFontFace> face;
  std::shared_ptr<const PhFontFace> fallback; // null for none
  float fallbackSize = 1.0f;
  float fallbackOffset = 0.0f;

  bool operator==(const PhFontChoice &) const = default;
};

// A font as an asset: the face (PhFontFace) a subclass names --
// PhFileFontResource a project file, PhSystemFontResource an OS-installed face
// resolved through PhFontSystem.
class PH_API PhFontResource : public PhResource {
public:
  PhFontResource();

  // The face, never null (not ready until loaded). Choosing another face
  // replaces it whole; one taken here stays open, glyphs and all, for as long
  // as it is held -- a layout holds the one it was laid out with.
  virtual std::shared_ptr<const PhFontFace> face() const { return _face.get(); }
  bool isFaceReady() const {
    const auto now = face();
    return now && now->isReady();
  }
  // With what goes with it, of a PhFontSetResource. Any thread.
  virtual PhFontChoice choice() const { return {face()}; }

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

// Of a text that says so itself. Its own fallback font goes before that of
// `font`, the size is a part of the one there, and it is moved on from where
// that has it. One the machine has without a font.
PH_API PhFontChoice phFontChoiceOf(const PhFontResource *font,
                                   const PhFontResource *fallbackFont,
                                   float fallbackSize, float fallbackOffset);
