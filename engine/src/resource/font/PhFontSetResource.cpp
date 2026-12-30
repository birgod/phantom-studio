#include "resource/font/PhFontSetResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhLog.hpp"
#include "font/PhFontFallback.hpp"
#include "font/PhTextLayout.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

PhFontSetResource::PhFontSetResource()
    : _set(std::make_shared<const PhFontSet>()) {}

void PhFontSetResource::put(PhFontSet set) {
  // A text loads the font it is set in, and that once.
  if (isLoaded())
    for (const PhRef<PhFontResource> &font : {set.font, set.fallbackFont})
      if (font)
        font->load();
  _set.set(std::make_shared<const PhFontSet>(std::move(set)));
  incrementVersion();
}

void PhFontSetResource::onLoad() {
  const auto set = _set.get();
  for (const PhRef<PhFontResource> &font : {set->font, set->fallbackFont})
    if (font)
      font->load();
}

bool PhFontSetResource::leadsHere(const PhFontResource *font) const {
  if (font == this)
    return true;
  const auto *other = dynamic_cast<const PhFontSetResource *>(font);
  if (!other)
    return false;
  const auto set = other->_set.get();
  return leadsHere(set->font.get()) || leadsHere(set->fallbackFont.get());
}

void PhFontSetResource::setFont(PhRef<PhFontResource> font) {
  PhFontSet set = *_set.get();
  if (set.font.get() == font.get())
    return;
  if (leadsHere(font.get())) {
    PH_LOG_WARN("{}: a font set cannot be a font of itself", name());
    return;
  }
  set.font = std::move(font);
  put(std::move(set));
  notifyPropertyChanged("font");
}

void PhFontSetResource::setFallbackFont(PhRef<PhFontResource> font) {
  PhFontSet set = *_set.get();
  if (set.fallbackFont.get() == font.get())
    return;
  if (leadsHere(font.get())) {
    PH_LOG_WARN("{}: a font set cannot be a font of itself", name());
    return;
  }
  set.fallbackFont = std::move(font);
  put(std::move(set));
  notifyPropertyChanged("fallbackFont");
}

void PhFontSetResource::setFallbackSize(float size) {
  if (!std::isfinite(size))
    return;
  PhFontSet set = *_set.get();
  size = std::clamp(size, kPhLeastFallbackSize, kPhMostFallbackSize);
  if (std::exchange(set.fallbackSize, size) == size)
    return;
  put(std::move(set));
  notifyPropertyChanged("fallbackSize");
}

void PhFontSetResource::setFallbackOffset(float offset) {
  if (!std::isfinite(offset))
    return;
  PhFontSet set = *_set.get();
  if (std::exchange(set.fallbackOffset, offset) == offset)
    return;
  put(std::move(set));
  notifyPropertyChanged("fallbackOffset");
}

std::shared_ptr<const PhFontFace> PhFontSetResource::face() const {
  const auto set = _set.get();
  if (set->font)
    return set->font->face();
  static const auto kNone = std::make_shared<const PhFontFace>();
  const auto usual = phUsualFace();
  return usual ? usual : kNone;
}

PhFontChoice PhFontSetResource::choice() const {
  const auto set = _set.get();
  return phFontChoiceOf(set->font.get(), set->fallbackFont.get(),
                        set->fallbackSize, set->fallbackOffset);
}

PhFontSet PhFontSetResource::unfolded(PhFontSet set) {
  while (const auto *other =
             dynamic_cast<const PhFontSetResource *>(set.font.get())) {
    const auto in = other->_set.get();
    set.font = in->font;
    if (!set.fallbackFont)
      set.fallbackFont = in->fallbackFont;
    set.fallbackSize = std::clamp(set.fallbackSize * in->fallbackSize,
                                  kPhLeastFallbackSize, kPhMostFallbackSize);
    set.fallbackOffset += in->fallbackOffset;
  }
  while (const auto *other =
             dynamic_cast<const PhFontSetResource *>(set.fallbackFont.get()))
    set.fallbackFont = PhRef<PhFontResource>(other->font());
  return set;
}

PH_REGISTRATION {
  using Set = PhFontSetResource;
  PhType<Set>("FontSetResource")
      .module("Resource")
      .constructor<>()
      .base<PhFontResource>()
      .typeMeta(PhMeta::Label, "Font Set")
      .typeMeta(PhMeta::Description,
                "Fonts that go together, as a Latin and a Japanese one. Choose "
                "it as the font of a text; all texts in it follow a change.")
      .property("font", &Set::font, &Set::setFont)
      .meta(PhMeta::Description,
            "None is one of the machine's own, which may be another on another "
            "machine.")
      .property("fallbackFont", &Set::fallbackFont, &Set::setFallbackFont)
      .meta(PhMeta::Description,
            "For the letters the font lacks, as Japanese ones beside a Latin "
            "font. None is one of the machine's own that goes with it.")
      .property("fallbackSize", &Set::fallbackSize, &Set::setFallbackSize)
      .meta(PhMeta::Min, kPhLeastFallbackSize)
      .meta(PhMeta::Max, kPhMostFallbackSize)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How large the letters the font lacks are beside its own: 0.9 is a "
            "tenth smaller.")
      .property("fallbackOffset", &Set::fallbackOffset, &Set::setFallbackOffset)
      .meta(PhMeta::Step, 0.01)
      .meta(
          PhMeta::Description,
          "How far up those letters are moved, as a part of the font size; to "
          "the right in lines that go down.");
}
