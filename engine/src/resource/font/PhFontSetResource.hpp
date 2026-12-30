#pragma once

#include "core/PhRef.hpp"
#include "core/PhSnapshot.hpp"
#include "reflection/PhApi.hpp"
#include "resource/font/PhFontResource.hpp"

#include <memory>

// Fonts that go together: one, and another for the letters it has not, with how
// large those are beside its own and how far up (PhTextSettings).
struct PhFontSet {
  PhRef<PhFontResource> font; // one the machine has without it
  PhRef<PhFontResource> fallbackFont;
  float fallbackSize = 1.0f;
  float fallbackOffset = 0.0f;
};

// A PhFontSet under a name, chosen as any font is: the texts that are set in it
// all follow what is changed here.
//
// A font of it may be another set. As the font it brings along what it has, but
// what is said here goes before that (phFontChoiceOf); as the fallback font it
// is its font alone. None may lead back to this one.
class PH_API PhFontSetResource : public PhFontResource {
public:
  PhFontSetResource();

  PhRef<PhFontResource> font() const { return _set.get()->font; }
  void setFont(PhRef<PhFontResource> font);
  PhRef<PhFontResource> fallbackFont() const {
    return _set.get()->fallbackFont;
  }
  void setFallbackFont(PhRef<PhFontResource> font);
  float fallbackSize() const { return _set.get()->fallbackSize; }
  void setFallbackSize(float size);
  float fallbackOffset() const { return _set.get()->fallbackOffset; }
  void setFallbackOffset(float offset);

  std::shared_ptr<const PhFontFace> face() const override;
  PhFontChoice choice() const override;

  // The same with no set in it: what a text shows that has all this.
  static PhFontSet unfolded(PhFontSet set);

protected:
  void onLoad() override;
  void onUnload() override {}
  std::string faceFile() const override { return {}; }

private:
  void put(PhFontSet set);
  bool leadsHere(const PhFontResource *font) const;

  // Whole, as texts of several scenes read it while it is edited.
  PhSnapshot<PhFontSet> _set;
};
