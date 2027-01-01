#pragma once

#include "core/PhColor.hpp"
#include "core/PhGradient.hpp"
#include "core/PhOutlines.hpp"
#include "core/PhRef.hpp"
#include "font/PhTextLayout.hpp" // PhTextAlign
#include "math/PhRect.hpp"
#include "math/PhVector.hpp" // PhVector2f
#include "reflection/PhApi.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "scene/composite/components/PhMaterialProvider2d.hpp"
#include "scene/composite/components/PhShapeLayerComponent.hpp"
#include "scene/composite/components/PhShapeProvider2d.hpp"

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

class PhShape2d;
class PhMaterial2d;
class PhFontResource;
class PhVectorDocument;
struct PhTextSettings;

// Draws a text string in a 2D scene via the source/renderer split: contributes
// the glyph geometry (vector triangles) and the text material to the node's
// PhRendererLayerComponent. Glyphs are laid out by PhTextLayout and normalized
// to the node's [0,1] frame so text is crisp at any scale and composes with
// warp / mask. Always content-sized (node.size tracks the text) and always
// vector.
class PH_API PhTextLayerComponent : public PhLayerComponent,
                                    public PhShapeProvider2d,
                                    public PhMaterialProvider2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  using Join = PhOutlines::Pen::Join;
  using Fill = PhShapeLayerComponent::Fill;
  using Spread = PhShapeLayerComponent::Spread;
  // What a gradient goes over from its start to its end.
  enum class GradientOver : uint8_t {
    Text,    // all of it
    Lines,   // each of them anew, from its first letter to its last one
    Letters, // each of them, which are all as high as their line
  };

  PhTextLayerComponent();
  ~PhTextLayerComponent() override;

  PhTextLayerComponent(const PhTextLayerComponent &) = delete;
  PhTextLayerComponent &operator=(const PhTextLayerComponent &) = delete;

  void setText(const std::string &text);
  const std::string &text() const;

  // Text pixel size (scales the content, preserving aspect; drives node.size).
  void setFontSize(int pixelSize);
  int fontSize() const;

  // What is inside of the letters: the colour, or a gradient over all of the
  // text. Each letter has its part of that where it is written, and takes it
  // along wherever it is moved.
  void setFill(Fill fill);
  Fill fill() const;
  void setColor(const PhColor &color);
  PhColor color() const;
  // As those of a PhShapeLayerComponent, on the layer without its outline.
  bool hasGradient() const;
  bool isGradientRound() const;
  bool hasGradientEnds() const;
  void setFillGradient(const PhGradient &gradient);
  PhGradient fillGradient() const;
  void setGradientStart(const PhVector2f &at);
  PhVector2f gradientStart() const;
  void setGradientEnd(const PhVector2f &at);
  PhVector2f gradientEnd() const;
  void setGradientFocus(const PhVector2f &at);
  PhVector2f gradientFocus() const;
  void setGradientAspect(float aspect);
  float gradientAspect() const;
  void setGradientSpread(Spread spread);
  Spread gradientSpread() const;
  void setGradientOffset(float offset);
  float gradientOffset() const;
  void setGradientOver(GradientOver over);
  GradientOver gradientOver() const;
  // The first of the lines or the letters that have one each: on the layer,
  // from 0 to 1, and how large in pixels what it is made for is, which is
  // fitted into each of them. None where it goes over all of the text, or
  // nothing is there.
  struct GradientPart {
    PhRectf on;
    PhVector2f size;
  };
  std::optional<GradientPart> gradientPart(GradientOver over) const;

  void setAlign(PhTextAlign align);
  PhTextAlign align() const;

  void setLineSpacing(float spacing);
  float lineSpacing() const;
  // Between a letter and the next, as a part of the font size.
  void setLetterSpacing(float spacing);
  float letterSpacing() const;

  // How long a line may be, in pixels of the layer, before it goes on in the
  // next; 0 for as long as it is. The layer is as wide then, and one made wider
  // or narrower has its lines broken anew. Not along a path.
  void setWrapLength(float length);
  float wrapLength() const;
  // Has a Japanese text go on in the next line with a whole phrase.
  void setWrapsAtPhrases(bool wraps);
  bool wrapsAtPhrases() const;
  // Lines that go on in the next are as long as they may be, and what is
  // missing goes between their letters or words.
  void setJustified(bool justified);
  bool isJustified() const;
  // Brackets, commas and full stops without the empty half they have, and
  // those that a line has no room for beyond its end (PhTextSettings).
  void setClosesUpPunctuation(bool closes);
  bool closesUpPunctuation() const;
  void setHangsPunctuation(bool hangs);
  bool hangsPunctuation() const;
  // Has the text say how its letters are read, as phReadRuby() has it: small
  // ones over them.
  void setReadsRuby(bool reads);
  bool readsRuby() const;
  // The text without what those are written with.
  const std::string &plainText() const;
  // Lines that go down, from right to left. Not along a path.
  void setVertical(bool vertical);
  bool isVertical() const;
  // Numbers of so many digits at most stand upright in those, side by side.
  void setUprightDigits(int digits);
  int uprightDigits() const;

  // A line around each letter, in pixels of the layer: half of its width lies
  // outside of them. None at 0.
  void setOutlineWidth(float width);
  float outlineWidth() const;
  // Whether there is one to see, of whichever colour.
  bool hasOutline() const;
  // That colour, or a gradient of its own, which is like that of what is
  // inside.
  void setOutlineFill(Fill fill);
  Fill outlineFill() const;
  void setOutlineColor(const PhColor &color);
  PhColor outlineColor() const;
  bool hasOutlineGradient() const;
  bool isOutlineGradientRound() const;
  bool hasOutlineGradientEnds() const;
  void setOutlineGradient(const PhGradient &gradient);
  PhGradient outlineGradient() const;
  void setOutlineGradientStart(const PhVector2f &at);
  PhVector2f outlineGradientStart() const;
  void setOutlineGradientEnd(const PhVector2f &at);
  PhVector2f outlineGradientEnd() const;
  void setOutlineGradientFocus(const PhVector2f &at);
  PhVector2f outlineGradientFocus() const;
  void setOutlineGradientAspect(float aspect);
  float outlineGradientAspect() const;
  void setOutlineGradientSpread(Spread spread);
  Spread outlineGradientSpread() const;
  void setOutlineGradientOffset(float offset);
  float outlineGradientOffset() const;
  void setOutlineGradientOver(GradientOver over);
  GradientOver outlineGradientOver() const;
  void setOutlineJoin(Join join);
  Join outlineJoin() const;
  // Behind all letters, and else over them.
  void setOutlineBehind(bool behind);
  bool outlineBehind() const;

  // Whether it is wrapped at its phrases, or something on the layer moves them,
  // so that where they are parted is to be seen.
  bool usesPhrases() const;

  // Lines with anything in them, as they are wrapped, all of the text there.
  int lineCount() const;

  // Without the outline, which reaches past it.
  PhVector2f contentSize() const;
  // Where it begins, in pixels from the lower left corner of that: on the side
  // it is aligned to, in the middle of its first line.
  PhVector2f beginning() const;

  // PhRef (not a bare shared_ptr) so reflection tags the property as a
  // resource reference (refType) for serialization and the inspector.
  // One of the machine's own when there is none.
  void setFont(PhRef<PhFontResource> font);
  PhRef<PhFontResource> font() const;
  // What the letters are of that the font has not, as Japanese ones beside a
  // Latin font. Those neither has are of a font of the machine's own.
  void setFallbackFont(PhRef<PhFontResource> font);
  PhRef<PhFontResource> fallbackFont() const;
  // How large those are beside the letters of the font, and how far up they are
  // moved, as a part of the font size (PhTextSettings).
  void setFallbackSize(float size);
  float fallbackSize() const;
  void setFallbackOffset(float offset);
  float fallbackOffset() const;

  // What is seen of it just now, as curves on a page as large as the layer:
  // something for each letter, named after it, and the lines around them. One
  // that is drawn in part is there as a whole. `asWritten`: as if nothing moved
  // its letters.
  PhVectorDocument drawing(bool asWritten = false);

  // PhShapeProvider2d / PhMaterialProvider2d.
  const PhShape2d *shape() const override;
  std::span<const Overlay> overlays() const override;
  PhMaterial2d *material() const override;

  // Its letters, where something moves them.
  std::vector<PhVectorTransform> shownParts() const override;
  // By its own outline and those of each PhTextOutlineLayerComponent beside it.
  float shownBeyond() const override;
  // Around the letters along a path.
  std::optional<PhLayerFrame> shownFrame() const override;

  void onUpdateContent() override;
  // It is as large as what is written.
  bool keepsLayerSize() const override { return true; }
  void onLoad() override;
  void onMadeNew() override;

protected:
  void onOwnerChanged() override;

private:
  bool updateLayout();
  // Lays out what a Text Counter makes of the text, where the text is.
  void showCounted(const PhFontFace &face, const PhTextSettings &settings);
  void updateContentSize();
  void syncLayerSize();
  // On an external node resize, refit fontSize so node.size == contentSize
  // stays consistent (the resize scales the text, aspect-locked). Of a text
  // whose lines are wrapped it is how long they may be that changes.
  void syncTextToLayer();
  void rebuild();
};
