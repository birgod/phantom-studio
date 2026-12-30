#include "command/property/PhFontSetEdits.hpp"

#include "command/property/PhPropertyEditSession.hpp"
#include "core/PhObject.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "scene/3d/components/PhTextComponent3d.hpp"
#include "scene/composite/components/PhTextLayerComponent.hpp"

namespace {

template <typename Text> std::optional<PhFontSet> setOf(PhObject &object) {
  const auto *text = dynamic_cast<const Text *>(&object);
  if (!text)
    return std::nullopt;
  return PhFontSet{text->font(), text->fallbackFont(), text->fallbackSize(),
                   text->fallbackOffset()};
}

} // namespace

bool phHasFontSet(const PhTypeInfo &type) {
  return type.name() == "TextLayerComponent" ||
         type.name() == "TextComponent3d";
}

std::optional<PhFontSet> phFontSetOf(PhObject &text) {
  if (auto set = setOf<PhTextLayerComponent>(text))
    return set;
  return setOf<PhTextComponent3d>(text);
}

void phUseFontSet(PhCommandServer *commands, PhObject &text,
                  const std::shared_ptr<PhFontSetResource> &set) {
  if (!phFontSetOf(text))
    return;
  PhPropertyEditSession session;
  session.begin();
  session.apply(commands, &text, "font",
                PhVariant(std::shared_ptr<PhFontResource>(set)));
  session.apply(commands, &text, "fallbackFont",
                PhVariant(std::shared_ptr<PhFontResource>()));
  session.apply(commands, &text, "fallbackSize", PhVariant(1.0f));
  session.apply(commands, &text, "fallbackOffset", PhVariant(0.0f));
  session.end(commands);
}
