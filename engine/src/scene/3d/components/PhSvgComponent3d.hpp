#pragma once

#include "resource/vector/PhSvgResource.hpp"
#include "scene/3d/components/PhMeshModifierComponents3d.hpp"

#include <memory>

// An SVG as a solid: the mesh its node draws is the picture, given a
// thickness, its middle at the node. It is seen the right way round looking
// along +Z, as the editor's Front view does.
//
// Its colours are the mesh's, which the renderer's materials multiply theirs
// with: a white one shows them as they are. The faces have the first material
// and the sides the second; with one alone, everything has it, and the sides
// are coloured as the edge they start from. The mesh modifiers after it go on
// from there, and Mesh Copies makes copies of it.
class PH_API PhSvgComponent3d : public PhMeshModifierComponent3d {
public:
  PhSvgComponent3d();
  ~PhSvgComponent3d() override;

  PhRef<PhSvgResource> picture() const;
  void setPicture(PhRef<PhSvgResource> picture);
  // Of the longer side of the picture, in metres.
  float size() const { return _size; }
  void setSize(float metres);
  float depth() const { return _depth; }
  void setDepth(float metres);
  float bevel() const { return _bevel; }
  void setBevel(float metres);
  int bevelSteps() const { return _bevelSteps; }
  void setBevelSteps(int steps);
  bool bevelled() const { return _bevel > 0.0f; }
  // Off: white, for the material's own.
  bool colored() const { return _colored; }
  void setColored(bool colored) { change(_colored, colored, "colored"); }

protected:
  Mesh modify(const Mesh &mesh) override;
  bool lookAround() override;
  bool needsMesh() const override { return false; }
  void onUnload() override;

private:
  PhRef<PhSvgResource> _picture;
  float _size = 1.0f;
  float _depth = 0.1f;
  float _bevel = 0.01f;
  int _bevelSteps = 3;
  bool _colored = true;

  std::shared_ptr<const PhSvgResource::Drawing> _drawing;
  bool _ownSides = false; // the renderer has a material for them
  bool _lit = true;       // and reads colours as light
};
