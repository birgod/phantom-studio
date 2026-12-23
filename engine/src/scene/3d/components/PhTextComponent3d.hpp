#pragma once

#include "core/PhMeshExtrude.hpp"
#include "font/PhTextLayout.hpp" // PhTextAlign
#include "scene/3d/components/PhMeshModifierComponents3d.hpp"

#include <memory>
#include <string>
#include <unordered_map>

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

protected:
  Mesh modify(const Mesh &mesh) override;
  bool lookAround() override;
  bool needsMesh() const override { return false; }
  void onUnload() override;

private:
  using Letter = PhMeshExtrude::Solid;
  // Makes those of `layout` that are not there yet.
  void makeLetters(const PhTextLayout &layout);

  std::string _text = "Text";
  PhRef<PhFontResource> _font;
  float _size = 0.5f;
  float _depth = 0.1f;
  float _bevel = 0.01f;
  int _bevelSteps = 3;
  PhTextAlign _align = PhTextAlign::Center;
  float _lineSpacing = 1.0f;

  // Held, so that a font chosen meanwhile does not close it.
  std::shared_ptr<const PhFontFace> _face;
  bool _ownSides = true; // the renderer has a material for them
  // Each by itself, its pen at the origin: a text that changes from step to
  // step is mostly of the same ones.
  std::unordered_map<char32_t, Letter> _letters;
};
