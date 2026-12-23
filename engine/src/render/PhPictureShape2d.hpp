#pragma once

#include "core/PhColor.hpp"
#include "core/PhVectorPicture.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhMaterial2d.hpp"
#include "render/PhShape2d.hpp"

#include <memory>
#include <optional>

class PhImage;

// A drawing of outlines (PhVectorPicture) as PhShapeRenderer2d draws it: its
// triangles, whose corners say where in the paint of their shape they are, and
// the colours of the paints as a picture, for PhPictureMaterial2d.
struct PH_API PhPictureShape2d {
  // Of a corner, beside its place in the paint and the row of its colours: 1
  // for a paint that goes outwards from a point, plus twice its Spread.
  static float kindOf(const PhVectorPaint &paint);

  PhShape2d shape; // in (0, 0)-(1, 1), Y up
  // A gradient has a row, and plain colours lie side by side in one. Null for
  // an empty drawing.
  std::shared_ptr<PhImage> colors;

  // `surface` is the picture's.
  static PhPictureShape2d make(const PhVectorPicture &picture,
                               const PhVectorPicture::Surface &surface);
};

// Draws what PhPictureShape2d makes. Its texture is `colors`, unsmoothed
// between rows by lying in the middle of them, clamped at its edges.
class PH_API PhPictureMaterial2d : public PhMaterial2d {
public:
  // Instead of the drawing's own colours, whose opacity stays.
  std::optional<PhColor> oneColor;

  void setColorsTexture(PhTextureResource *texture) { _colors = texture; }

  const char *shaderKey() const override { return "picture2d"; }
  const char *vertShaderPath() const override {
    return "exe://shader/picture2d.vert.spv";
  }
  const char *fragShaderPath() const override {
    return "exe://shader/picture2d.frag.spv";
  }
  bool usesTexture() const override { return true; }
  PhTextureResource *textureResource() const override { return _colors; }
  PhByteArray fragmentUniform(float opacity, bool hasTexture,
                              const PhColor &tint) const override;

private:
  PhTextureResource *_colors = nullptr;
};
