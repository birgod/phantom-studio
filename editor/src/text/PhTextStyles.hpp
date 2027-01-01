#pragma once

#include "common/PhEditorApi.hpp"
#include "common/PhNamedFiles.hpp"
#include <resource/font/PhFontSetResource.hpp>
#include <serialization/PhArchive.hpp>

#include <optional>
#include <string>
#include <vector>

class PhCommandServer;
class PhLayer;
class PhVectorDocument;
class QImage;
class QSize;

// How a text looks, all at once: what its letters are filled with, its outline,
// the Text Outlines beside it with their shadows and extrusions, and its glow.
// Not what it says, nor its font, its size and how it is set. There are some to
// begin with, and those somebody kept, a file each under user://textstyles.
namespace PhTextStyles {

struct Style {
  // Its widths, offsets and glow are for that, and go with the size of a text.
  float fontSize = 100.0f;
  PhArchive text;                  // that of the Text, by its properties
  std::vector<PhArchive> outlines; // each Text Outline, from the top
  PhArchive glow;                  // null for none
  bool operator==(const Style &) const = default;
};

// That of the text on a layer, as it is without keys; nothing without a text.
PH_EDITOR_API std::optional<Style> of(PhLayer &layer);
// Has the text there look so, and nothing else any more: what it has of Text
// Outlines and of a glow is changed, and what is missing or too much is added
// or taken away. What is locked stays. One step to undo; without `commands`
// none. False where nothing of it can be.
PH_EDITOR_API bool use(PhCommandServer *commands, PhLayer &layer,
                       const Style &style);

struct Preset {
  std::string name;
  Style style;
};
PH_EDITOR_API const std::vector<Preset> &presets();

using Saved = PhNamedFiles::File;
PH_EDITOR_API std::vector<Saved> all();
PH_EDITOR_API bool has(const std::string &name);
PH_EDITOR_API std::optional<Style> read(const std::string &id);
// As PhNamedFiles::write.
PH_EDITOR_API std::string save(const Style &style, const std::string &name,
                               std::string &error);
PH_EDITOR_API bool remove(const std::string &id);

// What styles are shown on: the first letters of a text, in its font.
struct Sample {
  PhFontSet fonts;
  std::string text;
};
PH_EDITOR_API Sample sampleOf(const PhLayer &layer);
PH_EDITOR_API PhVectorDocument drawing(const Sample &sample,
                                       const Style &style);
// That of `size` pixels; a glow is there about as it will be.
PH_EDITOR_API QImage picture(const Sample &sample, const Style &style,
                             const QSize &size);

} // namespace PhTextStyles