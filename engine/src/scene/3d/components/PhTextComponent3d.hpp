#pragma once

#include "core/PhMeshExtrude.hpp"
#include "font/PhTextLayout.hpp" // PhTextAlign
#include "scene/3d/components/PhMeshModifierComponents3d.hpp"

#include <array>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

class PhFontFace;
class PhFontResource;

// Letters as solids: the mesh its node draws is the text, given a thickness.
// It is read looking along +Z, as the editor's Front view does, and stands in
// the middle of the node, but for `align`, which says what side of it is there.
//
// The faces have the renderer's first material, laid over the whole text, and
// the sides its second; with one alone, everything has it. The mesh modifiers
// after it go on from there, and Mesh Copies makes copies of it.
class PH_API PhTextComponent3d : public PhMeshModifierComponent3d {
public:
  PhTextComponent3d();
  ~PhTextComponent3d() override;

  const std::string &text() const { return _text; }
  void setText(const std::string &text);
  PhRef<PhFontResource> font() const;
  void setFont(PhRef<PhFontResource> font);
  // What the letters are of that the font has not. Those neither has are of a
  // font of the machine's own.
  PhRef<PhFontResource> fallbackFont() const;
  void setFallbackFont(PhRef<PhFontResource> font);
  // How large those are beside the letters of the font, and how far up they are
  // moved, as a part of the size (PhTextSettings).
  float fallbackSize() const { return _fallbackSize; }
  void setFallbackSize(float size);
  float fallbackOffset() const { return _fallbackOffset; }
  void setFallbackOffset(float offset);
  // Of a line, in metres: what a font calls its em.
  float size() const { return _size; }
  void setSize(float metres);
  float depth() const { return _depth; }
  void setDepth(float metres);
  float bevel() const { return _bevel; }
  void setBevel(float metres);
  int bevelSteps() const { return _bevelSteps; }
  void setBevelSteps(int steps);
  bool bevelled() const { return _bevel > 0.0f; }
  PhTextAlign align() const { return _align; }
  void setAlign(PhTextAlign align);
  float lineSpacing() const { return _lineSpacing; }
  void setLineSpacing(float lines);
  // How long a line may be before it goes on in the next, in metres; 0 for as
  // long as it is.
  float wrapLength() const { return _wrapLength; }
  void setWrapLength(float metres);
  // Has a Japanese text go on in the next line with a whole phrase.
  bool wrapsAtPhrases() const { return _wrapsAtPhrases; }
  void setWrapsAtPhrases(bool wraps);
  // Lines that go on in the next are as long as they may be.
  bool isJustified() const { return _isJustified; }
  void setJustified(bool justified);
  // As PhTextSettings has them.
  bool closesUpPunctuation() const { return _closesUp; }
  void setClosesUpPunctuation(bool closes);
  bool hangsPunctuation() const { return _hangs; }
  void setHangsPunctuation(bool hangs);
  // Has the text say how its letters are read (phReadRuby).
  bool readsRuby() const { return _readsRuby; }
  void setReadsRuby(bool reads);
  // Lines that go down, from right to left.
  bool isVertical() const { return _isVertical; }
  void setVertical(bool vertical);
  // Numbers of so many digits at most stand upright in those, side by side.
  int uprightDigits() const { return _uprightDigits; }
  void setUprightDigits(int digits);

protected:
  Mesh modify(const Mesh &mesh) override;
  bool lookAround() override;
  bool needsMesh() const override { return false; }
  // Its letters, in the order they are read; what shows nothing, as a space, is
  // not among them. A picture on the faces is as large as a letter.
  bool takesApart() const override { return true; }
  std::shared_ptr<const Pieces> pieces() override;
  void onUnload() override;

private:
  struct Letter {
    PhMeshExtrude::Solid solid;
    // By itself, and where its middle is from the pen; made when asked for.
    std::shared_ptr<PhMesh3dResource> mesh;
    PhVector3f middle;
  };
  // One of a font's (PhFontFace::keyOf), as it lies in its line
  // (PhPositionedGlyph::shape).
  struct Glyph {
    uint64_t glyph = 0;
    std::array<float, 4> shape{};
    bool operator==(const Glyph &) const = default;
  };
  struct HashOf {
    size_t operator()(const Glyph &of) const {
      size_t hash = static_cast<size_t>(of.glyph);
      for (const float each : of.shape)
        hash = hash * 31 + std::hash<float>()(each);
      return hash;
    }
  };
  Glyph glyphOf(const PhTextLayout &layout, const PhPositionedGlyph &of) const {
    return {layout.faceOf(of, *_face).keyOf(of.glyph), of.shape};
  }
  PhTextLayout layoutOf() const;
  // Makes those of `layout` that are not there yet.
  void makeLetters(const PhTextLayout &layout);
  // Where the pen begins in the node's space, and the top of the text.
  struct Corner {
    float left = 0.0f;
    float top = 0.0f;
    float baseline = 0.0f;
  };
  Corner cornerOf(const PhTextLayout &layout) const;

  std::string _text = "Text";
  PhRef<PhFontResource> _font;
  PhRef<PhFontResource> _fallbackFont;
  float _fallbackSize = 1.0f;
  float _fallbackOffset = 0.0f;
  float _size = 0.5f;
  float _depth = 0.1f;
  float _bevel = 0.01f;
  int _bevelSteps = 3;
  PhTextAlign _align = PhTextAlign::Center;
  float _lineSpacing = 1.0f;
  float _wrapLength = 0.0f;
  bool _wrapsAtPhrases = false;
  bool _isJustified = false;
  bool _closesUp = false;
  bool _hangs = false;
  bool _readsRuby = false;
  bool _isVertical = false;
  int _uprightDigits = 2;

  // Held, so that a font chosen meanwhile does not close it.
  std::shared_ptr<const PhFontFace> _face;
  std::shared_ptr<const PhFontFace> _fallback; // null for none
  uint64_t _fontsRevision = 0; // of those there are for what it has not
  bool _ownSides = true;       // the renderer has a material for them
  // Each by itself, its pen at the origin: a text that changes from step to
  // step is mostly of the same ones.
  std::unordered_map<Glyph, Letter, HashOf> _letters;

  // pieces(), and what they were made of.
  std::shared_ptr<const Pieces> _apart;
  struct From {
    std::string text;
    std::shared_ptr<const PhFontFace> face, fallback;
    uint64_t fontsRevision = 0;
    float size = 0.0f, depth = 0.0f, bevel = 0.0f, lineSpacing = 0.0f,
          wrapLength = 0.0f, fallbackSize = 0.0f, fallbackOffset = 0.0f;
    int bevelSteps = 0, uprightDigits = 0;
    PhTextAlign align = PhTextAlign::Center;
    bool ownSides = false, wrapsAtPhrases = false, isJustified = false,
         closesUp = false, hangs = false, readsRuby = false, isVertical = false;
    bool operator==(const From &) const = default;
  };
  From _apartFrom;
};
